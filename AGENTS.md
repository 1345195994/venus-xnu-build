# Mi 11 `venus` port rules

- This tree is a research port. It is not an installable ROM and it must not
  claim hardware support until a real `venus` device has produced a readback
  log.
- Keep `backup/`, `dtb/`, `recovery/`, `research/`, Apple IPSW files, firmware,
  device serials, Wi-Fi addresses and kernel logs out of git.
- Use temporary `fastboot boot` images for bring-up. Never flash boot,
  vendor_boot, dtbo, vbmeta, modem, persist or recovery without a separate
  explicit user authorization for that exact operation.
- Treat every address, interrupt, memory range and panel/touch identifier as
  unknown until it comes from the Mi 11 live device tree or a source that is
  explicitly tied to `venus`.
- Run host-side validation before any device operation. Record observations,
  guesses and blockers separately in `NOTES.md`.
