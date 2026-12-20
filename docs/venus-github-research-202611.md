# GitHub 技术复查：Venus 性能路线（2026-11-12）

## 新的同机线索

公开的 [`Sulee7z/UniXNU-venus`](https://github.com/Sulee7z/UniXNU-venus)
仓库（提交 `9b1402a99d9ee37d8aa4a980eceff18a4c993e02`）针对同一款 Mi 11
（SM8350/Adreno 660）。其
[`A660-LIVE-DIAGNOSTICS.md`](https://github.com/Sulee7z/UniXNU-venus/blob/main/A660-LIVE-DIAGNOSTICS.md)
记录了一次作者授权的真机运行：GMU context、HFI cold start、GX、SQE/CP
ring、ZAP、已知值 `0x05e9a660` 的 CP 写入，以及两轮 user-client fence/BO
提交都通过。

这条证据不能直接替代本项目的验收。仓库目标是 iOS 17/XNU 10063，依赖外部
Zeta `NativeAdreno`/`ArmSmmu4K` 源码；手机日志和镜像不在公开仓库。该记录也
明确说明 Metal、显示 scanout、桌面渲染仍未验证，后续试验没有性能提升。
UniXNU 设备页还把当前 Venus 线标成“单 CPU平台”，并记录 Metal apparently
inactive，因此只能作为 A660 阶段顺序和诊断设计的参考。

## 可迁移的技术点

1. **A660 分阶段顺序**：先读取 GCC/GPUCC/SMMU，再建立 GMU SMMU context，
   解析 command DB 和 votes，完成 GMU/HFI cold start，随后 GX、SQE/ring/CP、
   ZAP、已知 CP 写入和 fence。每一步都要保留前置条件、readback 和失败状态。
2. **设备事实约束**：外部实现使用本机测得的 GPU fuse bin 0；不能把其他 Mi 11
   或旧板的 speed-bin 4 当成当前设备事实。
3. **诊断内存归属**：外部修复了把 Duo 2 物理 trace 地址带入 Venus 的问题，改用
   本机内核拥有的 BSS 缓冲区。当前 0169–0173 也应继续保持这种所有权边界。
4. **CPU framebuffer 先做 pacing**：
   [`ios-sunstone`](https://github.com/14sea/ios-sunstone) 在 XNU 8796 上使用
   60 Hz、双缓冲、背压和 fence；这比直接把复制循环改成无界 60 Hz 更适合做单变量
   延迟试验。它是 Adreno 619 参考，不是 Venus A660 验收。

## 本地已推进的主机工作

新增 `tools/prepare-venus-framebuffer-candidate.py`。它只修改已验收 UI 候选的
`sweetfb_hz=10` → `sweetfb_hz=60`，保留内核、ADT、双 A55、GPU/GMU gate 和
触控参数，重新生成 payload/vendor_boot，并运行独立镜像校验。生成目录为：

`backup/bootstrap174-20261108/performance-next/fb-rate-60/`

该候选的 vendor_boot SHA-256 为
`4d91a8144a006610372be4d0bd6ca9349fcd8571267d79fa5f9be2f93d54e32b`，命令仍为
596 字节；当前没有任何设备操作或部署授权。60 Hz 可能降低输入延迟，也可能因
CPU 复制负担增加而更卡，必须与 10 Hz 控制做真机 A/B。

## 后续阶段

- 先用同一恢复 UI 控制和 60 Hz 候选做屏幕交互、帧统计和持久日志对照。
- 再把本地 0169–0173 后端扩展到外部同机线索中的 CP known-value/fence 阶段；
  不直接复制 iOS17 ABI 或外部镜像。
- 最后单独做 A660 Metal publication 和 display scanout；只有已知像素、fence、
  swap 和桌面画面都通过后，才可宣称 GPU 对 UI 有性能收益。

所有新的手机 RAM boot、分区写入或 Recovery 读取仍需针对具体候选取得新的授权。
