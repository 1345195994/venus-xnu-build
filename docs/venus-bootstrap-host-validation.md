# Venus 启动诊断与主机验证（2026-11-08）

本轮继续 Mi 11 的 iOS 移植，先修正启动诊断中的旧机型硬件访问。
新增诊断只报告启动信息，不代表 USB 枚举、GPU 执行或性能提升。

## 已完成的 0174 与 shim 修改

- `sweet_usb_probe()` 对所有非零 `venus` 参数直接返回；`sweetusb=2`
  或任意 `venususb` 均不能重新开启 Apollo 的寄存器访问和 gadget DMA。
  真实 Recovery DT 的 USB PHY 为 `0x088e3000/0x114`、
  `qcom,usb-hsphy-snps-femto`，旧探针使用 `0x088e2000/0x400` 的 QUSB2
  寄存器及另一 SoC 的 GCC 偏移，不能用于 Venus。
- `sweet_fb_probe()` 同样禁止 Venus 进入旧 Apollo DPU/SMMU 探针。
  正常 AppleCLCD 的启动 framebuffer 路径保留；它从
  `PE_current_console()` 读取实际 boot-console 元数据。
- UFS ready 后、触控和 GPU 初始化前可打印 `VENUS BOOT174` 诊断。
  `venusfb=1` 只复制并检查 boot-console 的地址、尺寸、stride 和 depth；
  不解引用 framebuffer，不读取面板寄存器。`venususb` 只记录请求和
  `unavailable=native-clock-phy-owner`，没有 USB 侧带实现。
- 删除旧草稿添加的 `venuscap` worker 门控，0171 的七项 GPU 门控和
  0172/0173 的 capability reporting 保持原样。最终 worker SHA-256 为
  `285f44f4d8051742df2dd974adeae93e3e59853c08260ea7f7a13114597a0e15`。
- payload 构建脚本撤掉未经验收的 60 Hz 和 console 参数，显式关闭旧
  framebuffer probe。每次构建重新生成 shim，避免复用陈旧 Image。
  它现在要求匹配的 boot/vendor_boot 两份模板，将 payload 放入 vendor ramdisk，
  同时生成保留原 boot ramdisk 的 shim 镜像；不再生成只把 payload 放入
  boot ramdisk 的无效组合。它显式启用 handoff-only，跳过诊断停留模式；
  可选 ROOT_IMAGE 使用 `rd=md0`，无 ROOT_IMAGE 时使用现有 UFS 根卷。
  vendor cpio 超过 shim 的 64 MiB 解压上限会被拒绝。脚本只产出本地文件。
- shim 的 framebuffer 地址统一来自 `console.h` 的 Venus splash 定义。
  MMU 仅将可见的 18,432,000 字节（1,125 个 16 KiB 页）设为 Normal-NC，
  图像页面设为 Normal-WB，其余低 8 GiB 页面保留 Device 属性；不再将
  整个相邻 32 MiB 区域改为 Normal。范围、重叠和页表容量检查在写表前完成。
  这条 MMU 路径用于无 XNU payload 的 shim 诊断；XNU handoff 仍保持 MMU off。

0175 另行保护最早的 XNU 屏幕诊断：移除硬编码 stage 0 写入；bootstrap
映射根据真实 `genassym` 偏移核对 Boot_Video 的六个字段。C 控制台默认关闭，
只接受精确 Apollo 布局，Venus/未知布局及其 final alias、relocate 均保持关闭。
显式 disable 后不能通过后续配置重新开启。它没有新增 Venus 面板驱动。

后续打包审查还修复了当前 shim 源码中的一个无条件返回：原 segment 错误
返回位于检查分支外，导致有效 payload 也不能交接。现在先校验完整段表与
每一段向上取整到 8 字节后的源/目的边界，全部通过后才执行 copy/zero，
避免后续坏段造成部分写入或 BSS 长度下溢。34 个实际 segment-loop
ASan/UBSan 场景通过；不包含特权切换或真实物理内存执行。

## 验证及证据边界

可复跑的主机测试：

```sh
bash tools/test-venus-bootstrap.sh
python3 tools/tests/venus-bootstrap/test_early_console.py FINAL_XNU_SOURCE_DIRECTORY
bash tools/test-venus-gpu-service.sh
bash tools/test-venus-touch.sh
python3 tools/validate-repo.py
```

0174 验证结果：228 个 metadata 场景、1,728 个 USB prologue 门控场景、
25 个真实 DPU probe 函数门控场景、23 个页表场景和 3 个空输入检查通过
ASan/UBSan。页表测试独立解码全部 8 GiB 地址空间的每个 16 KiB 页面。
USB 测试只执行真实函数的硬件访问前 prologue；DPU 测试使用内存中的假 MMIO。
这些测试不访问手机。

0175 的 40 个实际 C 隔离场景及 30 个实际汇编比较流场景也已通过。
带完整已应用补丁的 XNU 源目录运行 bootstrap runner，可一起复查这些边界；
无该目录时 runner 会明确报告 early XNU integration 未检查。

全部 174 个项目补丁已在全新 `xnu-8796.141.3` 上逐项通过
`git apply --check` 并应用。`venus_bootstrap.c`、`sweet_usb.c`、
`sweet_ufs.c` 三个实际 BSD translation unit 已生成 ARM64 对象。
对象反汇编确认 USB 提前返回、metadata 外调范围及 UFS 初始化调用顺序。

本机的精确 C++ framebuffer TU 因缺少 `iig` 生成的 8796 DriverKit 头未完成。
另一次借用 SDK 27 生成头的兼容检查成功，单独标为混合版本检查。
0175 的四个实际 C TU、真实 genassym 偏移输出和对应 start.s 汇编则均已通过。

完整内核已由 [CI 42544318157](https://github.com/xhf0713/venus-xnu-build/actions/runs/42544318157)
编译和链接成功，精确代码提交为 `ff43377509979b5323268ea138238cc4535a1c9f`。
Linux validation、全部 Venus host contracts、macOS 构建、175 source contracts
及全部补丁/Wi-Fi 检查均成功。后续 shim 打包修复不改变这份内核的补丁集合。

最初的 MMU 诊断 shim AArch64 构建成功：Image 208,896 字节，C ABS64 重定位和未解析符号
均为 0；主机渲染图为 1440×3200。Image SHA-256：
`d76c640f94837c9236890ace8f6aab0499fd85e72051c1cdba22bcdac1bab5a0`。
它不是最终 handoff 候选；后续模式和 loader 修复后的镜像需使用候选独立回执。

本机证据保存在忽略目录：

- `out/host174/`：主控测试输出、独立 shim 构建、原始草稿及设备只读查询。
- `backup/bootstrap174-20261108/build-audit/`：补丁重放、真实编译命令、对象、
  对象边界检查及 manifest；不将生成头和二进制提交到 git。

## 设备状态与下一步

175 首轮 UI/bootstrap 候选已生成并通过严格独立核验，使用上述精确 CI 内核。
原 3,191,568 字节 ADT 逐字节保留，继续采用双 A55、10 Hz 与此前触控配置；
六项 GMU 观测/启动门控显式置 0，参数共 596 字节。该候选用于重新确认
内核交接、UI 和持久日志，不提供 GPU 加速或性能验收。

候选文件位于忽略目录 `backup/bootstrap174-20261108/candidate175/`：

| 文件 | 字节 | SHA-256 |
| --- | ---: | --- |
| `vendor-boot175-ui.img` | 24,834,048 | `e9c030c214c9fb2b7ba4b80e57c3bfadfd5062804941f746d7433274b963a478` |
| `shim-boot175.img` | 201,326,592 | `c15e807df9ab502c114e9bddcffff176803b3d6c830929592c46efab2580457d` |
| `shim/Image` | 208,896 | `d598b1530b90a23bdde8c495c1b002d65290443412fbcb6a25c9fdda20df4b90` |

独立核验没有导入生成器，已确认：原 boot ramdisk 和 vendor DTB 保留、
gzip/newc/内嵌 payload 一致、9 个内核段逐字节匹配、174/175 可执行符号存在、
596 字节参数未截断、ADT 与 boot_args 空间均在指定 RAM 内。
实际 shim ELF 的前四个调用依次为清屏、字符串、换行与 `loader_boot`，
不存在交接前的诊断停留。候选 13 个文件、246,438,281 字节已源/目标逐项
哈希备份，manifest SHA-256 为
`27ec63bb999cc8d74fa759b12abcb9ff4f63e0cb6558a70609510a6fbcc79836`。

同版本官方回退文件为 `recovery-templates/vendor_boot.img`，100,663,296 字节，
SHA-256 `a8a46e52885cf90348b57305e4a27e6a54d1c02b39c66b1af532bbfee9c4b97f`；
与候选使用相同的原始 DTB。它及 boot 模板均通过官方 API 的大小/哈希校验。

2026-11-08 19:02 America/Chicago 的只读查询确认：`product=venus`、B 槽、
bootloader 已解锁、非 userspace fastboot、B 槽未标为 unbootable，剩余重试次数 4。
ADB 无在线设备。以上只说明 bootloader 状态，不能证明 Android 或 iOS 正在运行。
本轮未执行 boot、reboot、flash、set_active 或分区写入。

早期 XNU 旧屏幕路径已由 0175 禁止在 Venus 上启用。完整内核 CI、候选独立
核验及回退文件检查均已通过，尚未进行设备运行验收。构建分支为
`xhf0713/venus-xnu-build:codex/venus-bootstrap175-20261108`。
GPU 的新 FW_INIT/HFI ACK、A78/X1/八核及持续负载表现仍需要实际设备回读。
项目 `AGENTS.md` 要求每个具体分区写入另获明确授权；旧试验授权不能重放。
