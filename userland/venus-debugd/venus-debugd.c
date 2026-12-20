/*
 * venus-debugd: lightweight token-authenticated LAN debug & control daemon
 * for iOS 16.7.16 on Xiaomi Mi 11 (venus).
 *
 * Links only libSystem.B.dylib. Reads a local-only secret token from
 * /usr/local/etc/venus-debugd.token (mode 0600, min 16 printable chars).
 * Every HTTP endpoint requires header "X-Venus-Token: <token>" (constant-time
 * compare).
 *
 * Endpoints:
 *   GET  /ping                     -> JSON health + uptime + log_pos
 *   GET  /sysinfo                  -> JSON uname, bootargs, en0/all IPv4s, log_pos
 *   GET  /log?pos=<N>&max=<M>      -> live SWEETLOG ring bytes (debug.sweetlog_read)
 *   GET  /ps                       -> process list via KERN_PROC_ALL
 *   GET  /ls?path=<DIR>            -> directory listing
 *   GET  /file?path=<PATH>         -> download file
 *   PUT  /file?path=<PATH>&mode=M  -> atomic file upload (creates parent dirs)
 *   DELETE /file?path=<PATH>       -> unlink file
 *   POST /exec                     -> newline-separated argv, returns stdout+stderr
 *   POST /kill?pid=<P>&sig=<S>     -> send signal to pid or ?name=<N>&sig=<S>
 *   POST /reboot                   -> sync() + reboot(RB_AUTOBOOT)
 */
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;
extern int reboot(int howto);
#ifndef RB_AUTOBOOT
#define RB_AUTOBOOT 0
#endif

#define DEFAULT_TOKEN_PATH "/usr/local/etc/venus-debugd.token"
#define DEFAULT_LOCK_PATH  "/var/run/venus-debugd.lock"
#define DEFAULT_PORT       52222
#define MAX_REQ_HDR        16384
#define MAX_UPLOAD_BYTES   (64u << 20)
#define MAX_EXEC_OUTPUT    (2u << 20)

static char g_token[128];
static size_t g_token_len;
static uint64_t g_start_ms;

static uint64_t
now_ms(void)
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return (uint64_t)tv.tv_sec * 1000ull + (uint64_t)(tv.tv_usec / 1000);
}

static void
log_msg(const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n > 0) {
		size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
		(void)write(2, buf, len);
	}
}

static bool
ct_equal(const char *a, size_t alen, const char *b, size_t blen)
{
	if (alen != blen) {
		return false;
	}
	unsigned char diff = 0;
	for (size_t i = 0; i < alen; i++) {
		diff |= (unsigned char)(a[i] ^ b[i]);
	}
	return diff == 0;
}

static bool
load_token(const char *path)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0) {
		log_msg("venus-debugd: cannot open token file %s (errno %d)\n", path, errno);
		return false;
	}
	ssize_t n = read(fd, g_token, sizeof(g_token) - 1);
	close(fd);
	if (n <= 0) {
		log_msg("venus-debugd: empty token file %s\n", path);
		return false;
	}
	g_token[n] = '\0';
	while (n > 0 && (g_token[n - 1] == '\n' || g_token[n - 1] == '\r' || g_token[n - 1] == ' ' || g_token[n - 1] == '\t')) {
		g_token[--n] = '\0';
	}
	if (n < 16) {
		log_msg("venus-debugd: token too short (%zd < 16)\n", n);
		return false;
	}
	for (ssize_t i = 0; i < n; i++) {
		if ((unsigned char)g_token[i] < 0x21 || (unsigned char)g_token[i] > 0x7e) {
			log_msg("venus-debugd: token has non-printable char\n");
			return false;
		}
	}
	g_token_len = (size_t)n;
	return true;
}

static bool
write_all(int fd, const void *buf, size_t len)
{
	const uint8_t *p = (const uint8_t *)buf;
	while (len > 0) {
		ssize_t w = write(fd, p, len);
		if (w < 0) {
			if (errno == EINTR) {
				continue;
			}
			return false;
		}
		p += (size_t)w;
		len -= (size_t)w;
	}
	return true;
}

static void
send_response(int fd, int code, const char *status, const char *ctype,
    const char *extra_hdrs, const void *body, size_t body_len)
{
	char hdr[1024];
	int n = snprintf(hdr, sizeof(hdr),
	    "HTTP/1.1 %d %s\r\n"
	    "Content-Type: %s\r\n"
	    "Content-Length: %zu\r\n"
	    "Connection: close\r\n"
	    "%s"
	    "\r\n",
	    code, status, ctype, body_len, extra_hdrs ? extra_hdrs : "");
	if (n > 0) {
		(void)write_all(fd, hdr, (size_t)n);
	}
	if (body != NULL && body_len > 0) {
		(void)write_all(fd, body, body_len);
	}
}

static void
send_text(int fd, int code, const char *status, const char *msg)
{
	send_response(fd, code, status, "text/plain; charset=utf-8", NULL, msg, strlen(msg));
}

static int
hex_val(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static void
url_decode(const char *src, size_t srclen, char *dst, size_t dstsz)
{
	size_t o = 0;
	for (size_t i = 0; i < srclen && o + 1 < dstsz; i++) {
		if (src[i] == '%' && i + 2 < srclen) {
			int hi = hex_val(src[i + 1]);
			int lo = hex_val(src[i + 2]);
			if (hi >= 0 && lo >= 0) {
				dst[o++] = (char)((hi << 4) | lo);
				i += 2;
				continue;
			}
		} else if (src[i] == '+') {
			dst[o++] = ' ';
			continue;
		}
		dst[o++] = src[i];
	}
	dst[o] = '\0';
}

static bool
query_param(const char *query, const char *key, char *out, size_t outsz)
{
	if (query == NULL) {
		return false;
	}
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t plen = amp ? (size_t)(amp - p) : strlen(p);
		if (plen > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
			url_decode(p + klen + 1, plen - klen - 1, out, outsz);
			return true;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return false;
}

static bool
find_header(const char *hdrs, const char *name, char *out, size_t outsz)
{
	size_t nlen = strlen(name);
	const char *p = hdrs;
	while (*p) {
		const char *eol = strstr(p, "\r\n");
		size_t llen = eol ? (size_t)(eol - p) : strlen(p);
		if (llen > nlen + 1 && strncasecmp(p, name, nlen) == 0 && p[nlen] == ':') {
			const char *v = p + nlen + 1;
			size_t vlen = llen - nlen - 1;
			while (vlen > 0 && (*v == ' ' || *v == '\t')) {
				v++;
				vlen--;
			}
			while (vlen > 0 && (v[vlen - 1] == ' ' || v[vlen - 1] == '\t')) {
				vlen--;
			}
			if (vlen >= outsz) {
				vlen = outsz - 1;
			}
			memcpy(out, v, vlen);
			out[vlen] = '\0';
			return true;
		}
		if (!eol) break;
		p = eol + 2;
	}
	return false;
}

static uint64_t
get_sweetlog_pos(void)
{
	uint64_t pos = 0;
	size_t sz = sizeof(pos);
	if (sysctlbyname("debug.sweetlog_pos", &pos, &sz, NULL, 0) != 0) {
		return 0;
	}
	return pos;
}

static void
json_escape_append(char *dst, size_t dstsz, size_t *off, const char *src)
{
	for (const unsigned char *p = (const unsigned char *)src; *p && *off + 6 < dstsz; p++) {
		if (*p == '"' || *p == '\\') {
			dst[(*off)++] = '\\';
			dst[(*off)++] = (char)*p;
		} else if (*p == '\n') {
			dst[(*off)++] = '\\';
			dst[(*off)++] = 'n';
		} else if (*p == '\r') {
			dst[(*off)++] = '\\';
			dst[(*off)++] = 'r';
		} else if (*p == '\t') {
			dst[(*off)++] = '\\';
			dst[(*off)++] = 't';
		} else if (*p >= 0x20 && *p < 0x7f) {
			dst[(*off)++] = (char)*p;
		} else {
			*off += (size_t)snprintf(dst + *off, dstsz - *off, "\\u%04x", (unsigned)*p);
		}
	}
	dst[*off] = '\0';
}

static void
handle_ping(int fd)
{
	char body[256];
	snprintf(body, sizeof(body),
	    "{\"ok\":true,\"service\":\"venus-debugd\",\"pid\":%d,\"uid\":%u,\"uptime_ms\":%llu,\"log_pos\":%llu}\n",
	    (int)getpid(), (unsigned)getuid(),
	    (unsigned long long)(now_ms() - g_start_ms),
	    (unsigned long long)get_sweetlog_pos());
	send_response(fd, 200, "OK", "application/json", NULL, body, strlen(body));
}

static void
handle_sysinfo(int fd)
{
	struct utsname uts;
	memset(&uts, 0, sizeof(uts));
	(void)uname(&uts);

	char bootargs[1024] = "";
	size_t bsz = sizeof(bootargs) - 1;
	(void)sysctlbyname("kern.bootargs", bootargs, &bsz, NULL, 0);

	char out[4096];
	size_t off = 0;
	off += (size_t)snprintf(out + off, sizeof(out) - off,
	    "{\"pid\":%d,\"uid\":%u,\"uptime_ms\":%llu,\"log_pos\":%llu,\"sysname\":\"",
	    (int)getpid(), (unsigned)getuid(),
	    (unsigned long long)(now_ms() - g_start_ms),
	    (unsigned long long)get_sweetlog_pos());
	json_escape_append(out, sizeof(out), &off, uts.sysname);
	off += (size_t)snprintf(out + off, sizeof(out) - off, "\",\"release\":\"");
	json_escape_append(out, sizeof(out), &off, uts.release);
	off += (size_t)snprintf(out + off, sizeof(out) - off, "\",\"version\":\"");
	json_escape_append(out, sizeof(out), &off, uts.version);
	off += (size_t)snprintf(out + off, sizeof(out) - off, "\",\"machine\":\"");
	json_escape_append(out, sizeof(out), &off, uts.machine);
	off += (size_t)snprintf(out + off, sizeof(out) - off, "\",\"bootargs\":\"");
	json_escape_append(out, sizeof(out), &off, bootargs);
	off += (size_t)snprintf(out + off, sizeof(out) - off, "\",\"addrs\":[");

	struct ifaddrs *ifa = NULL;
	bool first = true;
	if (getifaddrs(&ifa) == 0 && ifa != NULL) {
		for (struct ifaddrs *cur = ifa; cur != NULL; cur = cur->ifa_next) {
			if (cur->ifa_addr == NULL || cur->ifa_addr->sa_family != AF_INET) {
				continue;
			}
			char ip[INET_ADDRSTRLEN] = "";
			struct sockaddr_in *sin = (struct sockaddr_in *)cur->ifa_addr;
			if (inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip)) == NULL) {
				continue;
			}
			if (off + 128 < sizeof(out)) {
				off += (size_t)snprintf(out + off, sizeof(out) - off,
				    "%s{\"if\":\"%s\",\"ip\":\"%s\"}", first ? "" : ",",
				    cur->ifa_name ? cur->ifa_name : "?", ip);
				first = false;
			}
		}
		freeifaddrs(ifa);
	}
	off += (size_t)snprintf(out + off, sizeof(out) - off, "]}\n");
	send_response(fd, 200, "OK", "application/json", NULL, out, off);
}

static void
handle_log(int fd, const char *query)
{
	char val[64];
	uint64_t req_pos = 0;
	uint32_t max_bytes = 65536;
	if (query_param(query, "pos", val, sizeof(val))) {
		req_pos = strtoull(val, NULL, 10);
	}
	if (query_param(query, "max", val, sizeof(val))) {
		unsigned long m = strtoul(val, NULL, 10);
		if (m > 0 && m <= 65536) {
			max_bytes = (uint32_t)m;
		}
	}

	size_t bufsz = 16 + (size_t)max_bytes;
	uint8_t *buf = (uint8_t *)malloc(bufsz);
	if (buf == NULL) {
		send_text(fd, 500, "Internal Server Error", "oom\n");
		return;
	}
	size_t outsz = bufsz;
	if (sysctlbyname("debug.sweetlog_read", buf, &outsz, &req_pos, sizeof(req_pos)) != 0) {
		int e = errno;
		free(buf);
		char err[128];
		snprintf(err, sizeof(err), "debug.sweetlog_read failed: errno %d (%s)\n", e, strerror(e));
		send_text(fd, 501, "Not Implemented", err);
		return;
	}
	if (outsz < 16) {
		free(buf);
		send_text(fd, 500, "Internal Server Error", "short sysctl reply\n");
		return;
	}
	uint64_t start_pos = 0, next_pos = 0;
	memcpy(&start_pos, buf, 8);
	memcpy(&next_pos, buf + 8, 8);
	uint64_t total_pos = get_sweetlog_pos();
	char extra[256];
	snprintf(extra, sizeof(extra),
	    "X-Log-Start: %llu\r\nX-Log-Next: %llu\r\nX-Log-Total: %llu\r\n",
	    (unsigned long long)start_pos, (unsigned long long)next_pos, (unsigned long long)total_pos);
	send_response(fd, 200, "OK", "application/octet-stream", extra, buf + 16, outsz - 16);
	free(buf);
}

static void
handle_ps(int fd)
{
	int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0 };
	size_t sz = 0;
	if (sysctl(mib, 4, NULL, &sz, NULL, 0) != 0 || sz == 0) {
		send_text(fd, 500, "Internal Server Error", "sysctl KERN_PROC_ALL size failed\n");
		return;
	}
	sz += sz / 4 + 4096;
	struct kinfo_proc *procs = (struct kinfo_proc *)malloc(sz);
	if (procs == NULL) {
		send_text(fd, 500, "Internal Server Error", "oom\n");
		return;
	}
	if (sysctl(mib, 4, procs, &sz, NULL, 0) != 0) {
		free(procs);
		send_text(fd, 500, "Internal Server Error", "sysctl KERN_PROC_ALL failed\n");
		return;
	}
	size_t count = sz / sizeof(struct kinfo_proc);
	size_t cap = count * 96 + 256;
	char *out = (char *)malloc(cap);
	if (out == NULL) {
		free(procs);
		send_text(fd, 500, "Internal Server Error", "oom\n");
		return;
	}
	size_t off = (size_t)snprintf(out, cap, "%-6s %-6s %-6s %s\n", "PID", "PPID", "UID", "COMM");
	for (size_t i = 0; i < count && off + 80 < cap; i++) {
		pid_t pid = procs[i].kp_proc.p_pid;
		pid_t ppid = procs[i].kp_eproc.e_ppid;
		uid_t uid = procs[i].kp_eproc.e_ucred.cr_uid;
		const char *comm = procs[i].kp_proc.p_comm;
		off += (size_t)snprintf(out + off, cap - off, "%-6d %-6d %-6u %s\n",
		    (int)pid, (int)ppid, (unsigned)uid, comm);
	}
	send_response(fd, 200, "OK", "text/plain; charset=utf-8", NULL, out, off);
	free(out);
	free(procs);
}

static void
handle_ls(int fd, const char *query)
{
	char path[1024] = "/";
	(void)query_param(query, "path", path, sizeof(path));
	DIR *dir = opendir(path);
	if (dir == NULL) {
		char err[256];
		snprintf(err, sizeof(err), "opendir(%s): %s\n", path, strerror(errno));
		send_text(fd, 404, "Not Found", err);
		return;
	}
	size_t cap = 65536;
	char *out = (char *)malloc(cap);
	if (out == NULL) {
		closedir(dir);
		send_text(fd, 500, "Internal Server Error", "oom\n");
		return;
	}
	size_t off = 0;
	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
			continue;
		}
		char full[1400];
		snprintf(full, sizeof(full), "%s/%s", strcmp(path, "/") == 0 ? "" : path, de->d_name);
		struct stat st;
		char type = '?';
		unsigned mode = 0, uid = 0, gid = 0;
		unsigned long long size = 0;
		if (lstat(full, &st) == 0) {
			type = S_ISDIR(st.st_mode) ? 'd' : S_ISLNK(st.st_mode) ? 'l' : S_ISREG(st.st_mode) ? '-' : 'o';
			mode = (unsigned)(st.st_mode & 07777);
			uid = (unsigned)st.st_uid;
			gid = (unsigned)st.st_gid;
			size = (unsigned long long)st.st_size;
		}
		if (off + 512 > cap) {
			size_t ncap = cap * 2;
			char *nbuf = (char *)realloc(out, ncap);
			if (nbuf == NULL) break;
			out = nbuf;
			cap = ncap;
		}
		off += (size_t)snprintf(out + off, cap - off, "%c %04o %5u:%-5u %10llu %s\n",
		    type, mode, uid, gid, size, de->d_name);
	}
	closedir(dir);
	send_response(fd, 200, "OK", "text/plain; charset=utf-8", NULL, out, off);
	free(out);
}

static void
handle_get_file(int fd, const char *query)
{
	char path[1024];
	if (!query_param(query, "path", path, sizeof(path)) || path[0] != '/') {
		send_text(fd, 400, "Bad Request", "missing absolute path\n");
		return;
	}
	int ffd = open(path, O_RDONLY);
	if (ffd < 0) {
		char err[256];
		snprintf(err, sizeof(err), "open(%s): %s\n", path, strerror(errno));
		send_text(fd, 404, "Not Found", err);
		return;
	}
	struct stat st;
	if (fstat(ffd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(ffd);
		send_text(fd, 400, "Bad Request", "not a regular file\n");
		return;
	}
	if ((uint64_t)st.st_size > MAX_UPLOAD_BYTES) {
		close(ffd);
		send_text(fd, 413, "Payload Too Large", "file > 64 MiB\n");
		return;
	}
	char hdr[256];
	int hn = snprintf(hdr, sizeof(hdr),
	    "HTTP/1.1 200 OK\r\n"
	    "Content-Type: application/octet-stream\r\n"
	    "Content-Length: %llu\r\n"
	    "Connection: close\r\n\r\n",
	    (unsigned long long)st.st_size);
	(void)write_all(fd, hdr, (size_t)hn);
	uint8_t buf[32768];
	for (;;) {
		ssize_t r = read(ffd, buf, sizeof(buf));
		if (r <= 0) break;
		if (!write_all(fd, buf, (size_t)r)) break;
	}
	close(ffd);
}

static int
mkdir_parents(const char *path)
{
	char tmp[1024];
	if (strlcpy(tmp, path, sizeof(tmp)) >= sizeof(tmp)) {
		return ENAMETOOLONG;
	}
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
				return errno;
			}
			*p = '/';
		}
	}
	return 0;
}

static void
handle_put_file(int fd, const char *query, const uint8_t *init_body, size_t init_len, size_t content_len)
{
	char path[1024];
	if (!query_param(query, "path", path, sizeof(path)) || path[0] != '/') {
		send_text(fd, 400, "Bad Request", "missing absolute path\n");
		return;
	}
	if (content_len > MAX_UPLOAD_BYTES) {
		send_text(fd, 413, "Payload Too Large", "upload > 64 MiB\n");
		return;
	}
	unsigned mode = 0644;
	char mstr[32];
	if (query_param(query, "mode", mstr, sizeof(mstr))) {
		mode = (unsigned)strtoul(mstr, NULL, 8) & 07777;
	}
	int merr = mkdir_parents(path);
	if (merr != 0) {
		char err[256];
		snprintf(err, sizeof(err), "mkdir_parents(%s): %s\n", path, strerror(merr));
		send_text(fd, 500, "Internal Server Error", err);
		return;
	}
	char tmp_path[1100];
	snprintf(tmp_path, sizeof(tmp_path), "%s.venus.tmp.%d", path, (int)getpid());
	int ffd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, (mode_t)mode);
	if (ffd < 0) {
		char err[256];
		snprintf(err, sizeof(err), "open(%s): %s\n", tmp_path, strerror(errno));
		send_text(fd, 500, "Internal Server Error", err);
		return;
	}

	size_t written = 0;
	if (init_len > 0) {
		size_t take = init_len > content_len ? content_len : init_len;
		if (!write_all(ffd, init_body, take)) {
			close(ffd);
			unlink(tmp_path);
			send_text(fd, 500, "Internal Server Error", "write failed\n");
			return;
		}
		written += take;
	}
	uint8_t buf[32768];
	while (written < content_len) {
		size_t need = content_len - written;
		if (need > sizeof(buf)) need = sizeof(buf);
		ssize_t r = read(fd, buf, need);
		if (r <= 0) {
			close(ffd);
			unlink(tmp_path);
			send_text(fd, 400, "Bad Request", "truncated body\n");
			return;
		}
		if (!write_all(ffd, buf, (size_t)r)) {
			close(ffd);
			unlink(tmp_path);
			send_text(fd, 500, "Internal Server Error", "write failed\n");
			return;
		}
		written += (size_t)r;
	}
	(void)fchmod(ffd, (mode_t)mode);
	(void)fsync(ffd);
	close(ffd);
	if (rename(tmp_path, path) != 0) {
		int e = errno;
		unlink(tmp_path);
		char err[256];
		snprintf(err, sizeof(err), "rename(%s): %s\n", path, strerror(e));
		send_text(fd, 500, "Internal Server Error", err);
		return;
	}
	char ok[256];
	snprintf(ok, sizeof(ok), "{\"ok\":true,\"path\":\"%s\",\"bytes\":%zu,\"mode\":\"%04o\"}\n",
	    path, written, mode);
	send_response(fd, 200, "OK", "application/json", NULL, ok, strlen(ok));
}

static void
handle_exec(int fd, const char *hdrs, const uint8_t *init_body, size_t init_len, size_t content_len)
{
	if (content_len == 0 || content_len > 65536) {
		send_text(fd, 400, "Bad Request", "exec body must be 1..65536 bytes (newline-separated argv)\n");
		return;
	}
	char *body = (char *)malloc(content_len + 1);
	if (body == NULL) {
		send_text(fd, 500, "Internal Server Error", "oom\n");
		return;
	}
	size_t got = init_len > content_len ? content_len : init_len;
	if (got > 0) memcpy(body, init_body, got);
	while (got < content_len) {
		ssize_t r = read(fd, body + got, content_len - got);
		if (r <= 0) {
			free(body);
			send_text(fd, 400, "Bad Request", "truncated exec body\n");
			return;
		}
		got += (size_t)r;
	}
	body[content_len] = '\0';

	char *argv[128];
	int argc = 0;
	char *p = body;
	while (*p && argc < 127) {
		char *nl = strchr(p, '\n');
		if (nl) *nl = '\0';
		size_t l = strlen(p);
		if (l > 0 && p[l - 1] == '\r') p[l - 1] = '\0';
		if (p[0] != '\0' || argc > 0) {
			if (p[0] != '\0') argv[argc++] = p;
		}
		if (!nl) break;
		p = nl + 1;
	}
	argv[argc] = NULL;
	if (argc == 0) {
		free(body);
		send_text(fd, 400, "Bad Request", "empty argv\n");
		return;
	}

	int timeout_s = 30;
	char tstr[32];
	if (find_header(hdrs, "X-Timeout", tstr, sizeof(tstr))) {
		int v = atoi(tstr);
		if (v >= 1 && v <= 300) timeout_s = v;
	}

	int pipefd[2];
	if (pipe(pipefd) != 0) {
		free(body);
		send_text(fd, 500, "Internal Server Error", "pipe failed\n");
		return;
	}

	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_adddup2(&fa, pipefd[1], 1);
	posix_spawn_file_actions_adddup2(&fa, pipefd[1], 2);
	posix_spawn_file_actions_addclose(&fa, pipefd[0]);
	posix_spawn_file_actions_addclose(&fa, pipefd[1]);

	pid_t child = 0;
	int sp = posix_spawn(&child, argv[0], &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	close(pipefd[1]);
	if (sp != 0) {
		close(pipefd[0]);
		free(body);
		char err[256];
		snprintf(err, sizeof(err), "posix_spawn(%s): %s\n", argv[0], strerror(sp));
		send_text(fd, 500, "Internal Server Error", err);
		return;
	}

	size_t cap = 65536, outlen = 0;
	char *out = (char *)malloc(cap);
	uint64_t deadline = now_ms() + (uint64_t)timeout_s * 1000ull;
	bool timed_out = false;
	for (;;) {
		uint64_t cur = now_ms();
		if (cur >= deadline) {
			timed_out = true;
			kill(child, SIGKILL);
			break;
		}
		struct pollfd pfd = { .fd = pipefd[0], .events = POLLIN };
		int rem = (int)(deadline - cur);
		int pr = poll(&pfd, 1, rem > 500 ? 500 : rem);
		if (pr > 0) {
			if (out != NULL && outlen + 4096 > cap && cap < MAX_EXEC_OUTPUT) {
				size_t ncap = cap * 2;
				if (ncap > MAX_EXEC_OUTPUT) ncap = MAX_EXEC_OUTPUT;
				char *nb = (char *)realloc(out, ncap);
				if (nb) { out = nb; cap = ncap; }
			}
			char tmp[4096];
			ssize_t r = read(pipefd[0], tmp, sizeof(tmp));
			if (r <= 0) break;
			if (out != NULL && outlen < cap) {
				size_t take = (size_t)r;
				if (outlen + take > cap) take = cap - outlen;
				memcpy(out + outlen, tmp, take);
				outlen += take;
			}
		} else if (pr < 0 && errno != EINTR) {
			break;
		}
	}
	close(pipefd[0]);

	int status = 0;
	(void)waitpid(child, &status, 0);
	int exit_code = timed_out ? 124 : WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;

	char extra[128];
	snprintf(extra, sizeof(extra), "X-Exit-Code: %d\r\nX-Timed-Out: %d\r\n", exit_code, timed_out ? 1 : 0);
	send_response(fd, 200, "OK", "text/plain; charset=utf-8", extra, out ? out : "", out ? outlen : 0);
	free(out);
	free(body);
}

static void
handle_kill(int fd, const char *query)
{
	char pstr[64], nstr[64], sstr[32];
	int sig = SIGTERM;
	if (query_param(query, "sig", sstr, sizeof(sstr))) {
		int s = atoi(sstr);
		if (s > 0 && s < 32) sig = s;
	}
	pid_t self = getpid();
	int killed = 0;
	if (query_param(query, "pid", pstr, sizeof(pstr))) {
		pid_t pid = (pid_t)atoi(pstr);
		if (pid <= 1 || pid == self) {
			send_text(fd, 400, "Bad Request", "refusing to signal pid <= 1 or self\n");
			return;
		}
		if (kill(pid, sig) != 0) {
			char err[128];
			snprintf(err, sizeof(err), "kill(%d, %d): %s\n", (int)pid, sig, strerror(errno));
			send_text(fd, 500, "Internal Server Error", err);
			return;
		}
		killed = 1;
	} else if (query_param(query, "name", nstr, sizeof(nstr)) && nstr[0] != '\0') {
		int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0 };
		size_t sz = 0;
		if (sysctl(mib, 4, NULL, &sz, NULL, 0) == 0 && sz > 0) {
			sz += sz / 4 + 4096;
			struct kinfo_proc *procs = (struct kinfo_proc *)malloc(sz);
			if (procs != NULL && sysctl(mib, 4, procs, &sz, NULL, 0) == 0) {
				size_t count = sz / sizeof(struct kinfo_proc);
				for (size_t i = 0; i < count; i++) {
					pid_t pid = procs[i].kp_proc.p_pid;
					if (pid <= 1 || pid == self) continue;
					if (strcmp(procs[i].kp_proc.p_comm, nstr) == 0) {
						if (kill(pid, sig) == 0) killed++;
					}
				}
			}
			free(procs);
		}
	} else {
		send_text(fd, 400, "Bad Request", "specify pid=<N> or name=<COMM>\n");
		return;
	}
	char ok[128];
	snprintf(ok, sizeof(ok), "{\"ok\":true,\"sig\":%d,\"signaled\":%d}\n", sig, killed);
	send_response(fd, 200, "OK", "application/json", NULL, ok, strlen(ok));
}

static void
handle_delete_file(int fd, const char *query)
{
	char path[1024];
	if (!query_param(query, "path", path, sizeof(path)) || path[0] != '/') {
		send_text(fd, 400, "Bad Request", "invalid path\n");
		return;
	}
	if (unlink(path) != 0) {
		char err[256];
		snprintf(err, sizeof(err), "unlink(%s): %s\n", path, strerror(errno));
		send_text(fd, errno == ENOENT ? 404 : 500, errno == ENOENT ? "Not Found" : "Internal Server Error", err);
		return;
	}
	char ok[256];
	snprintf(ok, sizeof(ok), "{\"ok\":true,\"deleted\":\"%s\"}\n", path);
	send_response(fd, 200, "OK", "application/json", NULL, ok, strlen(ok));
}

static void *
bt_tamer_thread(void *arg)
{
	(void)arg;
	static const unsigned delays[] = { 15, 30, 45, 60 };
	size_t idx = 0;
	for (;;) {
		sleep(delays[idx]);
		if (idx + 1 < sizeof(delays) / sizeof(delays[0])) {
			idx++;
		}
		if (access("/usr/local/bin/venus-tame-bt", X_OK) != 0) {
			continue;
		}
		char *argv[] = { "/usr/local/bin/venus-tame-bt", NULL };
		pid_t child = 0;
		if (posix_spawn(&child, argv[0], NULL, NULL, argv, environ) == 0) {
			int st = 0;
			(void)waitpid(child, &st, 0);
		}
	}
	return NULL;
}

static void *
client_thread(void *arg)
{
	int fd = *(int *)arg;
	free(arg);

	struct timeval tv = { .tv_sec = 20, .tv_usec = 0 };
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

	char buf[MAX_REQ_HDR + 1];
	size_t total = 0;
	char *hdr_end = NULL;
	while (total < MAX_REQ_HDR) {
		ssize_t r = read(fd, buf + total, MAX_REQ_HDR - total);
		if (r <= 0) break;
		total += (size_t)r;
		buf[total] = '\0';
		hdr_end = strstr(buf, "\r\n\r\n");
		if (hdr_end != NULL) break;
	}
	if (hdr_end == NULL) {
		close(fd);
		return NULL;
	}
	*hdr_end = '\0';
	const uint8_t *init_body = (const uint8_t *)(hdr_end + 4);
	size_t init_len = total - (size_t)(init_body - (const uint8_t *)buf);

	char *line_end = strstr(buf, "\r\n");
	if (line_end == NULL) {
		send_text(fd, 400, "Bad Request", "malformed request\n");
		close(fd);
		return NULL;
	}
	*line_end = '\0';
	const char *hdrs = line_end + 2;

	char method[16] = "", target[1200] = "";
	if (sscanf(buf, "%15s %1199s", method, target) != 2) {
		send_text(fd, 400, "Bad Request", "bad request line\n");
		close(fd);
		return NULL;
	}

	char tok[256] = "";
	if (!find_header(hdrs, "X-Venus-Token", tok, sizeof(tok)) ||
	    !ct_equal(tok, strlen(tok), g_token, g_token_len)) {
		send_text(fd, 401, "Unauthorized", "unauthorized\n");
		close(fd);
		return NULL;
	}

	size_t content_len = 0;
	char clstr[64] = "";
	if (find_header(hdrs, "Content-Length", clstr, sizeof(clstr))) {
		content_len = (size_t)strtoull(clstr, NULL, 10);
	}

	char *qmark = strchr(target, '?');
	const char *query = NULL;
	if (qmark) {
		*qmark = '\0';
		query = qmark + 1;
	}

	if (strcmp(method, "GET") == 0 && strcmp(target, "/ping") == 0) {
		handle_ping(fd);
	} else if (strcmp(method, "GET") == 0 && strcmp(target, "/sysinfo") == 0) {
		handle_sysinfo(fd);
	} else if (strcmp(method, "GET") == 0 && strcmp(target, "/log") == 0) {
		handle_log(fd, query);
	} else if (strcmp(method, "GET") == 0 && strcmp(target, "/ps") == 0) {
		handle_ps(fd);
	} else if (strcmp(method, "GET") == 0 && strcmp(target, "/ls") == 0) {
		handle_ls(fd, query);
	} else if (strcmp(method, "GET") == 0 && strcmp(target, "/file") == 0) {
		handle_get_file(fd, query);
	} else if (strcmp(method, "PUT") == 0 && strcmp(target, "/file") == 0) {
		handle_put_file(fd, query, init_body, init_len, content_len);
	} else if (strcmp(method, "DELETE") == 0 && strcmp(target, "/file") == 0) {
		handle_delete_file(fd, query);
	} else if (strcmp(method, "POST") == 0 && strcmp(target, "/exec") == 0) {
		handle_exec(fd, hdrs, init_body, init_len, content_len);
	} else if (strcmp(method, "POST") == 0 && strcmp(target, "/kill") == 0) {
		handle_kill(fd, query);
	} else if (strcmp(method, "POST") == 0 && strcmp(target, "/reboot") == 0) {
		send_response(fd, 200, "OK", "application/json", NULL, "{\"ok\":true,\"rebooting\":true}\n", 30);
		close(fd);
		sync();
		usleep(200000);
		(void)reboot(RB_AUTOBOOT);
		return NULL;
	} else {
		send_text(fd, 404, "Not Found", "unknown endpoint\n");
	}

	close(fd);
	return NULL;
}

int
main(int argc, char **argv)
{
	const char *token_path = DEFAULT_TOKEN_PATH;
	const char *lock_path = DEFAULT_LOCK_PATH;
	int port = DEFAULT_PORT;

	for (int i = 1; i + 1 < argc; i += 2) {
		if (strcmp(argv[i], "--token") == 0) {
			token_path = argv[i + 1];
		} else if (strcmp(argv[i], "--lock") == 0) {
			lock_path = argv[i + 1];
		} else if (strcmp(argv[i], "--port") == 0) {
			port = atoi(argv[i + 1]);
		}
	}

	signal(SIGPIPE, SIG_IGN);
	g_start_ms = now_ms();

	int lock_fd = open(lock_path, O_CREAT | O_RDWR, 0600);
	if (lock_fd >= 0) {
		if (flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
			close(lock_fd);
			return 0;
		}
	}

	if (!load_token(token_path)) {
		return 1;
	}

	int srv = socket(AF_INET, SOCK_STREAM, 0);
	if (srv < 0) {
		log_msg("venus-debugd: socket failed (%d)\n", errno);
		return 1;
	}
	int one = 1;
	setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	addr.sin_port = htons((uint16_t)port);

	if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		log_msg("venus-debugd: bind(:%d) failed (%d)\n", port, errno);
		close(srv);
		return 1;
	}
	if (listen(srv, 16) != 0) {
		log_msg("venus-debugd: listen failed (%d)\n", errno);
		close(srv);
		return 1;
	}

	log_msg("venus-debugd: listening on 0.0.0.0:%d (pid=%d, uid=%u)\n",
	    port, (int)getpid(), (unsigned)getuid());

	{
		pthread_t bth;
		if (pthread_create(&bth, NULL, bt_tamer_thread, NULL) == 0) {
			pthread_detach(bth);
		}
	}

	for (;;) {
		struct sockaddr_in peer;
		socklen_t plen = sizeof(peer);
		int cfd = accept(srv, (struct sockaddr *)&peer, &plen);
		if (cfd < 0) {
			if (errno == EINTR) continue;
			usleep(50000);
			continue;
		}
		int *arg = (int *)malloc(sizeof(int));
		if (arg == NULL) {
			close(cfd);
			continue;
		}
		*arg = cfd;
		pthread_t th;
		if (pthread_create(&th, NULL, client_thread, arg) == 0) {
			pthread_detach(th);
		} else {
			free(arg);
			close(cfd);
		}
	}
}
