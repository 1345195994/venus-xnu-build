# 交接文档：Xiaomi Mi 11 (venus / SM8350) 的 iOS 16 (XNU-8796) 移植

> 2026-11-08 续作：0175 完整内核 CI 42544318157、候选独立核验及副本复核均已通过；
> 尚未执行设备操作，等待新的具体分区授权。最新入口为
> `docs/venus-bootstrap-host-validation.md`。下文旧日期的三参数打包命令和
> `/tmp` 镜像路径是历史记录；当前 builder 要求 boot/vendor_boot 两份完整模板。

> 给接手的 Codex：读完这份就能接着干。所有路径、命令、坑都是实测过的。
> 工作目录：`/Users/xhf/Documents/ChatGPT/小米手机刷机IOS/venus-ios-port/`
> 迁移环境：macOS 主机（无 Linux 机器），手机 = Xiaomi Mi 11 (venus, SM8350/Snapdragon 888)。

## 当前状态（2026-11-01 UTC，双 A55 已能交互；继续 A78/X1 和 A660）

- **0155 dual10xcall 已真机通过采样验收**：实际 selected=2、2/2 初始化，
  CPU1 的 PSCI 目标为 `0x100`；两核 timer 持续推进。四轮 12 次实际跨核回调、
  payload/ACK 和双向时钟区间均通过，原始日志双读一致，主控独立重算通过。
  用户确认主页点击、滚动可用，并感觉稍微流畅一点。尚无量化 UI 提升比例，
  也不能据此称八核或 GPU 已可用。15 个运行文件已逐项校验备份。
- **0157–0158 CI build 成功**：commit `f93ae496`、run `41316350552`。
  0157 默认关闭，只读真实 cmd-db 资源 RAM；0158 把永久回调 slot 绑定到
  已知物理核对 `0/0x100`、`0/0x400`、`0/0x700`。原普通 xcall、GIC/PSCI 和
  时钟策略未改。三份镜像均已独立解包、校验、备份；A78 首轮于
  2026-11-01 15:20:31 UTC 启动一次，镜像 SHA 为
  `7ab07692a88330e41d03057601aff11f5c820103085478ed9e9b6e10b4dd52c2`。
  A78 的屏幕反馈和日志回读仍在等待；X1 组尚未部署。不要重放任何已消耗 intent。
- 158 三组均保留常驻触控、原四文件/ADT/DTB/RAM，关闭 TOP/CPUSTAT/FBST 和
  旧进程 sampler；只读 GPUOBS 开启，GPU 本身仍关闭。mask 组删除全部 `cpus=`。
  该组 startup 日志 requested=1/selected=2 属于现有默认显示，真实选择和 MPIDR
  必须另行核验。候选、冻结工具和运行资料在 `/tmp/venus-smp158/`。
- 本机专用 NVMEM cell 已双读确认 GPU **bin0**，当前 DT 的 DDR type 为 **8**。
  GMU/HFI API v2 的三项生命周期问题已修复并独立复核；0159 默认关闭的核心
  和 0160 原生 HFI 性能/带宽消息构造器已通过 CI build，分别为 run
  `41319301023`、`41322779790`。两次整体 workflow 的 validate 仍有此前
  0137 解析问题，不能称全流程绿灯。没有新增 GPU 初始化入口或硬件加速验收。
- **0161–0162 整体 CI 已全通过**：commit `0ede3a3b`、run `41326406670`，
  build、所有补丁检查和 Linux validate 均成功。0161 加入实际内核编译；0162
  升到 API v3，强制在固件上传后执行原生配置、IRQ 和精确 DDR ACK，再核读回
  后解除 CM3 reset。主机测试及组合补丁回放通过，但没有初始化调用者或硬件
  owner，GPU 仍关闭。0137 规范化为平衡上下文后，最终 UFS 源码字节未变，
  此前的 Linux validate 失败已消除。资料 194 文件已校验备份。
- **0163–0164 完整 CI 已通过**：commit `79ddb1af`、run `41332186914`，
  build、所有补丁检查和 Linux validate 均成功。163 提供真实 QMP 与现有 `rh_lock` 下的 ACTIVE
  ARC/BCM 传输；原触控十类读写 trace 相同，真实完成后才发布私有凭据。
  164 只读 GPLL0 与 CX→MX→MXC 资源，依赖查询仍为 `MISSING/held=0`。
  bootstrap 要求仅 GPLL0/XO/CX/MX/MXC，GMU/HUB 和 SMMU 总线留到后续阶段，
  避免初始化依赖循环。全部候选源码回放逐字节一致；164 额外仅注册两个 BSD
  object；后续 166 提供严格关闭缺省的只读入口。488 个源码、回执和整合文件已校验备份。
- **0165–0166 完整 CI 已通过**：commit `5eed37e8`、run `41334545717`，
  build、所有补丁检查和 Linux validate 均成功。165 提供实际 wired RAM/4 KiB
  页表、独占 NS SMMU namespace 和严格路由适配；缺少完整依赖 mask 127 时仍在任何
  SMMU MMIO 前停止。166 仅在五个显式参数均为 1 时启动只读 worker，等触控
  完成且通道锁空闲后注册一次，释放观测 scope 后输出。其最终 getter 窄修避免
  触控成功发布略早于解锁的竞态。候选逐字节回放通过，318 文件已校验备份。
  两部分尚无真机运行。166 独立镜像已准备并通过主控独立解包，SHA
  `ccd6f1cabbd5b17ffe7e5ec7d28ab5f12fe000b725923a0c901f576c9a7e9e7a`，
  24,768,512 B，参数 545 B。47 个冻结文件及主控回读共 50 文件已校验备份；
  没有 Recovery 身份、部署 intent 或实际运行日志，A78/X1/八核仍先行。
- **0167–0168 完整 CI 已通过**：commit `eb19ef81`、run `41337791651`。
  167 在既有 Apps-RSC owner 内实现原生 ACTIVE proxy 与 GPLL0 固定频率持有，
  最多授予五项基础依赖（mask 31）；后置 HUB/SMMU 总线尚由 169 实现。旧 Apps
  请求未知转为 DT proxy 最低 384 的政策会改变旧票，不能称为无下降保证；
  SLEEP/WAKE 未接管、无撤票路径。主控及独立审查通过，304 文件已校验。
  168 通过只读 ADT 数据接收本机固定 GMU 文件，源码不含固件字节；格式与来源
  校验不代表认证或执行。新工具 `tools/venus-add-gmu-firmware.py` 输出新 ADT，
  原节点和四个根文件全部保留。168 的 C/H 与封存版一致，额外仅注册一个 BSD object。
  这些组件尚无实际 GPU 启动调用者或真机运行。
- **0169–0171 完整 CI 已通过**：commit `5d189b03`、run
  `41341951875`；build、逐补丁检查和 Linux validate 均成功。169 接通实际原生 DT、
  163/167 通道与电源持有、161 准备、165 内存和 162 固件阶段；170 先核定并开启
  原生管理时钟，再按 cold-only 条件准备 GDSC，缺少真实准备凭据时禁止后端访问。
  DT 的 retain-regs 对应 bit11 只在 CX ON 确认后设置。169 也修正了低于当前
  XNU 4 GiB RAM 起点的旧分配上限，仍在首次控制器写入前检查实际 SMMU IAS/OAS，
  IOVA 保持 32 位。166 只读镜像不调用该分配路径，旧封存和镜像未改。
- 171 只在七个显式参数全部为 1、只读诊断关闭时启动一次。实际短轮询连续推进，
  等待和输出在后端确认没有活动 scope 后进行；释放失败后停止且保留资源。
  独立审查未发现确切阻断，29 个新 worker 边界模型及真实 BSD TU 通过；
  169/170 的联合模型、原生来源检查和独立零偏移回放也通过。主控共 771 文件、
  35,294,898 B 已源/目标逐项校验备份。模型和编译都不代表固件已经执行。
- 当前 FASTBOOT/ADB 只读枚举仍为空。手机最后一次已知操作仍为上述 A78 启动；
  屏幕反馈、Recovery 回读、X1 和八核试验均未完成。G1 镜像已离线准备并由主控
  独立解包通过：SHA `a2b0511be582ea87790586372aabbe793586b90549ac1a433090dec3ace80ed7`，
  25,653,248 B；实际 kernel UUID 为 `29e6b570-20db-3b95-96ed-8bd3feacb4a3`。
  37 个真实可执行定义、9 个内核段及实际入口已核验，575 B 参数明确开启七个
  driver gate。两个固定来源节点移除后，原 3,191,568 B ADT 和四个根文件逐字节
  恢复；DTB 和 RAM 不变。源/目标 18 文件、75,807,708 B 已哈希备份。
  G1 回读工具已完成，6 组工件边界、5 组解析边界及 19 个 Python 文件语法通过；
  独立只读复核未发现阻断。最终 55 项清单已由主控重哈希，连同 seal 共 56 文件、
  76,154,033 B 已备份。主机封存 SHA 为
  `cdd1891cc099a16563db86300d3bc1454f5b394ec579b4868caf00278d1d4970`。
  仍无 G1 设备 preflight、Recovery 身份、intent、运行日志或 owner acceptance。
  目标只到 fresh FW_INIT 和新序列 HFI version ACK，没有 3D、渲染或 UI 加速验收。
  不得重放旧 intent，也不得用主机测试替代 GPU 真机回读。
- 八核镜像已离线准备并由主控独立解包核验，复用精确 CI158 内核，参数为
  `cpumask=0xff`、无 `cpus`、`venusxcall=0`。工具有 253 个定向检查；实际
  部署门控仍为 false，缺 A78、X1 双读日志和用户交互验收，不得提前部署。
- 实际 DT、bin0、provider 和 Recovery 捕获已共 224 文件逐项校验备份至
  `backup/native-performance-20261101/complete-capture-v2/`；A78 的 10 个部署
  回执也已备份。新快照不包含尚未取得的 A78 运行日志。

## 此前阶段和验证边界

- 用户最新优先级为让 Mi 11 多核和 Adreno 660 实际发挥性能。继续驱动适配，
  不将日志减少、刷新参数或主机构建成功当作流畅度修复。
- **0154 CI build 已成功**：commit `651e7fb`、run `41306610630`，内核 ZIP CRC、
  SHA 和四类标记均验证；尚未上机。0155 追加默认关闭的跨核回调/时间基准观测，
  原正常 xcall/handler 不改；146 个主机场景、两个真实 TU 及独立补丁 replay 通过。
  这只是定位双核黑屏的候选，尚无跨核 ACK 或性能验收。
- 0155 首次 CI 漏导出私有头文件；已补 `EXPORT_MD_LIST`，运行时三文件不变。
  修正版 commit `06c7088`、run `41311100710` 的 build 成功，正在取内核。
  0156 另修复显式 `venus=1 cpumask=` 被默认单核计数截断的问题；无参数仍单核，
  只改拓扑选择，不改 PSCI/GIC/EPSS。2,352 场景/63,562 断言、真实 TU 和独立
  replay 通过；commit `463995e`、run `41311817945` 正构建。155 观测只接受
  physical 0/0x100，不能拿它为 0/0x400 或 0/0x700 的大核通信背书。

- **0153 single20keys 已上机并双读日志一致**，用户仍确认“能操作，仍然很卡”。
  两组观测均完成 30 个窗口；176 次复制平均 5.034 ms、最大 6.360 ms，
  最大排队约 53.926 ms，CPU 状态和短窗口周期仍与约 1.50 GHz 一致。
  统计包含启动和空闲，不能把 222 次提交除以 300 秒当作屏幕 FPS。
  完整回执及日志已校验备份至 `backup/keys153-20261101/runtime-single20keys/`。
- **只读按键映射实证成立**：arbiter VERSION `0x50020000`，PPID `0x013`
  对应 APID 83，PPID `0x18d` 对应 APID 117；两遍稳定、owner 为 APPS。
  本轮没有 PMIC 事务或 HID 生产者，实体按键仍未接通。
- chronod 单变量尝试已结束：用户感觉没有改善，运行日志仍执行了 chronod，
  实际 override 被系统重写为 315 B；只读 journal overlay 确认有效字节相同。
  因而此轮不能称作“成功禁用后的无改善”。原 401 B 回退镜像已启动一次，
  已完成 Recovery 双读运行日志；raw catalog 和 pending-journal overlay 均确认
  原 401 B、原 SHA 和五项配置恢复。42 个回执/数据文件已校验备份，试验线关闭。
- 新上游音频/蓝牙源码已审计，不能直接启动其 Apollo 后端。GPU 描述、
  实际 vendor 固件提取和纯解析检查已完成，主机 GMU/HFI 状态机正在实现。
  固件来自 LP 原始基底视图，Virtual A/B 的 COW 未验证；尚未加载、认证或启用 A660。
- 本次 Recovery 真机 MIDR 确认 CPU0–3=`0x412fd050`、CPU4–6=`0x411fd410`、
  CPU7=`0x411fd440`，三域所选频表上限分别为 1.8048/2.4192/2.8416 GHz。
  此为原生 Recovery 状态，不代表 XNU 已使用大核。KGSL 缓存型号为 Adreno660v2，
  10 档所选频表为 840–315 MHz，缓存 active 档为 315 MHz；未测实际 GPU 时钟。
  98 项只读捕获中唯一缺失为未挂载 debugfs 的 globals，未打开 KGSL 设备或 ioctl。

- 0150 single10 已进入桌面；两次用户实测相隔 **820.677 秒**，后一次仍能点击、
  返回、滚动。实际日志是 permanent=1/seconds=0，无 worker stop/panic；常驻触控
  已验收。卡顿仍然存在，声音、Wi-Fi、蓝牙、音量键和电源唤醒未接通。
- 0152 观测版也能进桌面并完成一分钟设置操作，但仍很卡。30 个显示窗口和
  30 组 CPU 短窗口均完整结束。CPU 频域 desired=12、状态指示 1497.6 MHz，
  周期计数与约 1.50 GHz 一致；这不是 CPU 利用率测量。109 次真实全屏复制
  平均 5.033 ms、最大 6.333 ms，锁等待最大 1.354 us。300 秒共 134 次提交，
  包含启动和空闲，不能据此公布屏幕 FPS。继续定位上游渲染/提交与双核黑屏。
- 0152 CI `85ebf1485cfbe10a49f44602a768f5aae6efb99b`、run `41295115764`。
  双读 tail SHA `147da7fdabe4a1b42f56ea86b55f6f39b3e256546895888a32d47f3eb9b978da`，
  console SHA `92def057d21e571cded6d8df238ed1b3816c33cee842b0e197dc223ff8d2fd75`。
  `/tmp/venus-perf151/runtime-analysis.json` 可复算；持久备份
  `backup/perf152-20261101/` 已读回核验。
- **0153 仅增加默认关闭的按键仲裁器只读诊断，尚未修复按键。** 双门控后只读
  VERSION 和稳定 PPID/APID/owner 映射，不访问 observer、不发 PMIC 事务或 HID。
  76 个 ASan/UBSan 场景、两个真实 XNU TU、只读 AST、独立审查及 153 补丁 replay 通过。
  CI `ff3ae70fc49d08cdcd2728416d7fe4540f83d873`、run `41299194084` 的 build 成功；
  validate 仍是已知 0137 本地解析 advisory。内核及三份镜像均已独立核验。
  首轮 single20keys 已完成，另备 single10keys、dual10keysdiag；后者恢复四进程栈采样，
  用于后续双核对照。不能把双核与 20 Hz 同时变化的一轮单独归因。
- 手机当前在 root ADB Recovery，0153 已恢复和读回一次，不重复其任何 intent。
  最新 0153 原生资料位于 `/tmp/venus-keys153/native-current/`；362 个所选硬件节点
  与前轮一致。部署前使用该轮 helper 完成哈希、未挂载根卷与 HFSX 预检。
  原成功根卷和历史镜像仍保留，**不重跑 root apply 或替换 userdata**。
- GPU 加速尚未接通；现有硬件后端是 Apollo/A650。芯片参数、GX domain、ZAP 和
  测试 framebuffer 等多处不匹配，保留旧 gate。GMU 节点名虽为 gmu@3d69000，
  实际 reg 是 **0x3d6a000/0x34000**，旧文档把节点名当地址有误。
  声音、无线和按键审计在 `/tmp/venus-perf151/`，GPU/SMP 审计在
  `/tmp/venus-gpu-review/` 与 `/tmp/venus-smp-review/`。
- 精确继续状态和分工见 `/tmp/venus-perf151/CURRENT-STATE.md`。原生固件、日志、
  设备身份和二进制仅保存在忽略的备份/临时目录。

## 前一阶段（0147 桌面可操作；0150 双核黑屏，单核对照）

- **0147 已验证主屏幕和设置交互。** 用户确认“能进入主屏幕,能点击,能滚动,但是就是非常卡”。
  持久日志双读一致，三条 L2C 请求均取得新 ACK；随后 AVDD/reset、ST 36/39
  ID、sysinfo、真实触点和 HID down/move/up 均成立。没有本轮 panic 或先前迁移 trap。
  原因链已收敛到保留 RSC 完成源；这不等于对电源轨的模拟电压测量。
- 可操作桌面的镜像、部署和日志回执在 `backup/first-desktop-20261101/`。
  操作后的完整根卷已保全，手机独立整卷哈希与主机、持久克隆均匹配
  `cb88c4620d7c37aca7f2d9e295ffae781273828d91656c54114afab7eaefe43b`。
  不重跑根卷 apply，也不替换 userdata。
- 卡顿轮实际为 `cpus=1`、CPU framebuffer 复制、缺省约 10 Hz 复制调度；
  6,729/8,967 行日志是 AKS，另有每秒 UFS 持久化及周期栈采样。
  这些是可确认的负担，尚没有 CPU 利用率或实测 FPS，不能分摊卡顿原因。
  详见 `/tmp/venus-touch148/performance-analysis.md`。
- 0148 增加显式 `stage3 + seconds=0` 常驻触控，仍保留故障停止和抬起；
  0149 增加 `sweetakslog=0`，仅省略成功日志，保留所有原业务返回和错误；
  0150 在线程上下文输出三次每核 timer IRQ 计数，用于验证 CPU1 持续工作。
  150 补丁 replay、67 个触控/223 个 RPMh 场景、parser/geometry、ASan/UBSan
  及四个真实 XNU 单文件编译通过，独立静态复核无新增阻断项。
- CI commit `bfe31f810d1dbd869019d795bf002025fa12bfe6`，run `41290060687` 的
  build 和全部补丁应用检查成功；单独 validate 仍因旧 0137 本地补丁解析报错。
  `single10`、`dual10`、`dual20` 三种配置均完成独立解包复核和备份，
  保留完整原 ADT、四个注入文件、DTB 与 RAM 窗口；不启用 CPUfreq 或 GPU。
  `dual20` 已刷 B 槽一次并于 `2026-11-01T09:06:02.976804+00:00` boot 原 shim；
  镜像 SHA `c5206fc70b4848027ec3b667115723df6b00db6bd0967127dcedebbf513fd851`。
  用户观察黑屏、没有苹果标志。随后已恢复 Recovery 并双读日志一致，SHA
  `e7496a7a6f7103e2e8d331185e007e501aa38109047851abee0718b355f0a4f5`。
  实际 CPU1 CPU_ON 返回 0，2/2 初始化和 SGI 通过；CPU1 timer 为
  56→283→1710，CPU0 为 13→45→231。不能归因为第二核未启动。
  常驻参数、新 L2C ACK、ST ID/HID 均成立，未捕获 panic/UI 进程崩溃；
  backboardd 只提交一帧后出现 display off，原因仍待定位，黑屏验收失败。
  完整回执在 `/tmp/venus-touch148/runtime-41290060687-dual20/`，已持久备份。
- **当前单核对照已启动**：同一 0150 内核、`single10`，恢复 `cpus=1` 和原
  10 Hz 设置，保留常驻和 quiet 参数。镜像 SHA
  `41bf2561f10277f1d60a160a38eaf7880e7421d860087f7389c970d29baf4ca4`，
  于 `2026-11-01T09:20:27.862697+00:00` boot 原 shim，用户确认“能进桌面，仍然很卡”。
  `/tmp/venus-touch148/deployment/41290060687/single10/` 的所有部署动作已成功一次，
  不重复。正在验证超过 600 秒触控；减少日志未解决明显卡顿，开始准备有界的
  framebuffer 复制耗时和只读域0频率状态观测，尚未取得新测量。
  公共 HID 分配失败、消费者重连和
  睡眠恢复仍是未解决边界。不要重跑任何既有根卷 apply。

## 前一阶段（0146 电源完成超时；0147 部署记录）

- 0146 用户确认锁屏出现、触控无反应。双读持久日志一致，SHA
  `4c3208bf86d968cb96d0cdbc191bb0d6d6297920dabfe5a92de72b659a28eee4`。
  RSC major2/count8/ncpt16，cmd-db唯一ldoc2=`0x42600`，全部8槽为空闲。
  屏蔽所选RSC完成源后仅提交第一条1800mV请求，最终status10101/idle1、
  IRQ0，未取得新ACK；errno60后冻结，reset保持低，AVDD和SPI均未执行。
  完成位可能陈旧，实际投票效果不确定；这轮不能用于判断SPI或原先ID0000。
- 0147保留继承已启用的RSC完成源，仅选择该类空ACTIVE槽；只读检查GICD
  INTID37的NS可见enable/active位与RWP，保持CPU转发受限；不写GIC或IRQ_EN。
  每trigger/轮询/新ACK接受前检查GIC与完整IRQ_EN无漂移，仍要求每条新IRQ、
  issued/complete/idle。组寄存器只记录，NS读取可能RAZ，不作安全组推断。
  147补丁replay、38触控/223电源故障场景、真实XNU单文件编译通过；独立静态
  复核通过。CI commit `59d4850`、run `41284995910` 的build与全部补丁检查成功；
  内核与4个镜像均完成独立复核和备份；Recovery预检通过。用户重连后
  已刷入一次vendor_boot_b并于 2026-11-01T07:55:31.367377+00:00 启动原handoff shim；
  后续已取得上述桌面和触摸证据，不重复这次部署。
- **已取得真实硅ID**：在当前Recovery，经`/proc/fts/driver_test`的固定FB读取，
  两次独立请求均返回成功及 `36 39`（小端0x3936），前置均缓存命中。
  `36 40`只是原生驱动编译常量，不能当实测ID。若后续需要SPI4恢复，应评估
  36/39的REG2/3F序列；尚未实现该回退，也没有触控固件烧录或校准。
- 手机在rootADB Recovery，bootid `41572d18-3743-4c69-8644-a74138335d32`。
  `/tmp/venus-touch147/native-recovery/receipt.json`保存本次供电框架状态、
  当前DT及两次ID。触控/RSC/GIC等119个关键节点与既有证据逐字节一致；
  Linux `/proc/interrupts`实际列出GIC37 apps_rsc和GPIO23 fts。
- 147候选、测试、构建/部署工具及原生ID回执在 `/tmp/venus-touch147/`，已备份
  `backup/touch147-20261101/`。146完整运行/恢复回执在相应backup目录。
  保持成功锁屏143的ADT、注入文件、DTB和RAM窗口；禁止重跑根卷apply。
  145用户报告的紫色形态/原因仍未确定。交互桌面已验收，常驻触控尚未验收。

## 前一阶段（2026-11-01 UTC 04:28，锁屏可刷新，触控未接通）

- 修复 Keychains uid 与 journal 后的首启已在 04:23 UTC 发出。用户照片
  明确显示 iOS 锁屏，随后确认时钟会变化、触摸无反应。**尚未进入可操作
  桌面**。本轮日志现已双读一致，确认 journaled 挂载，未再捕获先前迁移
  trap；Keychains 已自然创建 uid64/0600 的数据库、WAL 和 SHM。
- 本次锁屏的镜像、shim、用户照片、启动回执及修复后的启动前根卷克隆
  已保存在 `backup/first-lockscreen-20261101/`。根卷预期 SHA-256 仍为
  `8b878ad52b7bc71579fa1747f5029ad3b42a482c7c7695bce75a67d270896db7`。
- 当前 `venus=1 sweettouch=0`，0135 还在 Venus 分支跳过整个
  `sweet_touch_init()`。原驱动针对 Apollo NT36675，不能直接解除整组门控。
  实机 Recovery DT 的 Venus 是 ST FTS：`spi@a8c000/fts@0`，reset GPIO22、
  IRQ GPIO23、AVDD-enable GPIO132，1440x3200；现有 HID 坐标仍为 Apollo。
- 当前手机在 Recovery，root ADB 已连接。其 `spi1.0`→fts/event3 可产生真实
  触点，FW84.48，GENI TX/RX FIFO16、32bit；CONFIG_DEVMEM/DEBUG_FS 均未启用。
  已开始独立 Venus 驱动与通用 HID 坐标修正，候选在 `/tmp/venus-touch144/`，
  尚未上机。不要解除 Apollo 整组门控，也不要重跑已完成的根卷 apply。
- 已保全成功锁屏后的完整根卷：SHA-256
  `1b4e96758e2e505178b9e30293d1867b90d90fefdb4ea11663ed3b90f17ac07c`，
  逐块和手机独立整卷哈希一致；在上述 backup 目录的
  `post-lockscreen-capture/`。新日志位于 `lockscreen-readback/`，原生触控
  信息位于 `native-readback/`。没有读取钥匙串内容。
- **0144 已推 CI**：`92d05fdb345eddb63617edcba6400f64cbd9c6e7`，run
  `41275868469` 正在构建。144 补丁 replay、ASan/UBSan host 检查和真实 XNU
  单文件编译通过，独立审查无阻断项；尚未上机。打包使用
  `/tmp/venus-touch144/fetch-kernel.py RUN` 与
  `prepare-images.py KERNEL RUN`，保留锁屏版 ADT、文件和内存窗口。
  第一触控测试计划为 stage3 + 显式 GPIO22 reset，先完成总线/ID/sysinfo
  检查才扫描；当前为 600 秒诊断会话。若通过，仍需改为常驻并复测。

## 前一阶段（2026-11-01 UTC，Keychains 所有者与内部 journal）

- 同步诊断已从真机读回，9 次失败均为
  `load_certificate(com.apple.mobileactivation.ucrt) -> -25291`
  （errSecNotAvailable），向上包装为 keychain query / data migration /
  Migration failed。诊断二进制已从手机按路径定点读回，哈希与候选一致。
  日志 `/tmp/venus-nserror143/readback/console.txt`，关键最低层第 707 行。
- **已查明目录元数据错误**：手机 `/private/var/Keychains` 为 uid0/gid0/0755，
  没有 ACL 写授权、也没有数据库；securityd 使用 uid64/gid64。
  原始 20H392 APFS（只读且 Owners Enabled）该目录为 **uid64/gid0/0755**。
  与同版 Security-60420.140.26 的建库/错误映射源码相符。
  `/Library/Keychains` 链接目标也核对一致。没有编辑激活状态或迁移完成标志。
- 当前手机在 Recovery。已回写最新修复候选的 **100 个 4 KiB 块，400 KiB，
  20 处范围**；每处原值先匹配、卷头最后写、全部回读匹配。Keychains 的
  uid64/gid0/0755 和 8 MiB 内部 journal 已从手机读回；整卷独立 SHA-256
  已匹配：`8b878ad52b7bc71579fa1747f5029ad3b42a482c7c7695bce75a67d270896db7`。
- 最新原始快照 SHA-256：
  `735cba975c615acf05aab16e8563af61a16c02d8196eed5194ad615676987c44`。
  通过整卷分块哈希、变化块读回及独立手机整卷哈希保全；持久备份在
  `backup/recovery-20261031/keychain-20261101/`。本地副本重新 fsck 修复、
  仅恢复 Keychains uid，再用原生 diskutil 启用内部 journal；最终只读
  fsck 与独立 journal 结构检查通过。详细资料 `/tmp/venus-keychain143/`。
  原生命令还轮换了少量 FSEvents 日志、清理一个 HFS 临时孤儿，另有一块
  未分配区的探测残留；完整范围审查排除了未知数据/权限改动。
- **下一步首次启动这份修复后的根卷**：使用既有 nserror143 诊断 vendor
  镜像和原 handoff shim。必须回读真实 `journaled` 挂载、钥匙串自然建库、
  mobileactivationd 与 SpringBoard 的新状态，再看锁屏/桌面。还不能声称
  运行时问题已解决。旧的两个 apply 脚本均已执行，不能原样重跑。

## 此前轮次（2026-10-31 晚，Recovery 日志读回）

- **当前在同步 NSError 诊断启动中**：新镜像
  `/tmp/venus-nserror143/vendor_boot143-diagnostic.img`（SHA-256
  `f969d1ce6cb392d6149373690b96929614731c096cb0d9aa7d0c1ad457e082cf`）
  已刷 `vendor_boot_b` 并 boot 原 shim，尚待读取这次诊断日志。
  保持原内核、cmdline 和 ADT 其他内容，仅通过 sweet-files 加入服务的
  同步错误输出副本；它仍执行原迁移失败和 trap，不改变激活状态。
  原件及完整恢复镜像已准备：
  `/tmp/venus-nserror143/vendor_boot143-restore.img`。
  **仅刷回旧 display 镜像不会恢复服务二进制**，需要启动上述 restore
  镜像（或使用完整原件回写）。相关备份在 `backup/recovery-20261031/`。
- **修复后的首次 iOS 测试仍然失败（UTC 2026-11-01 03:40）**：用户
  仍观察到苹果标志后渐暗黑屏；新日志双读一致，6 次 mobileactivationd
  仍在 `0x1bf3bc` trap，SpringBoard 仍在同一激活状态 XPC 等待链。
  本次日志没有先前 HFS 分配错误或 kernel panic；卷头 attributes 为
  `0x80000000`，不再带运行时不一致位。这不代替新一轮完整 fsck。
  完整回执与日志在 `/tmp/venus-postrepair143/`。
  Recovery 到 fastboot 的 USB 曾未重连，用户拔插后恢复；bootloader
  重启瞬间的一次 set_active 报 USB pipe 错误，重新枚举后执行成功，
  未重复刷写。后续 Recovery 切换也需要拔插 USB 才重新枚举。
- **文件系统修复已回写并验证**：在 root ADB Recovery 保存完整
  HFSX 原始快照（16,835,895,296 字节）并与
  手机独立计算的 SHA-256 匹配：
  `1a5ff5048c678a746461fb611dfecd3c92c64efec47913ef6b995402e45547dd`。
  持久备份及回退差异放在 `backup/recovery-20261031/`（git 忽略），备份
  文件另行计算哈希也一致。
  本地副本经 `fsck_hfs -fy` 修复，独立 `-fn` 检查通过。只改 82 个
  4 KiB 块（328 KiB，24 处范围）：38 块目录/分配记录，44 块用于把
  重叠日志/临时数据移至空闲块并建立 DamagedFiles 链接。
  使用 Recovery `dd` 按精确偏移写入，全部原值先核对，卷头最后写，
  每处及最终全部改动块回读一致；没有格式化或重刷整个 userdata。
  修复后整卷预期 SHA-256：
  `205150e60894dd0c4c0cc9b4f2beb79dca5361a2649c6ed91bb60e3ac178eab4`。
  设备整卷校验结果见 `/tmp/venus-readlog143-20261031/repaired-device-hash-receipt.json`。
- **下一步读取同步诊断中的具体 NSError**，再决定修复哪个操作。
  尚未改动激活/迁移状态文件；不要据文件系统修复或缺少 data_ark 就
  声称迁移失败已解决。诊断候选只修改一个原 call、664 字节零填充区
  和两页签名哈希；原 XML/DER entitlements 保持，独立静态审查和严格
  签名检查通过。实际执行和输出仍需设备日志证明。
- 从手机快照核验：19 个 Cryptex 文件的内容、uid/gid 和权限全部正确；
  mobileactivationd 二进制与原始 20H392 完全相同。
  原始 HFS catalog 证明该服务的容器
  `CD1CFD4D-7260-4993-9411-968CA4049B7A/Library/internal` 为空，确实没有
  `data_ark.plist`。Library 等目录 mode 000 配有 iOS systemusers
  （gid 299，含 mobile）的 ACL；宿主 Mac 无法遍历不是手机权限错误。
  原始目录解析和 25 份 .ips 在 `/tmp/venus-hfs-inspect/`，也已备份。
  .ips 没有具体 NSError，只有 1 份与当前启动的 PID+PC 精确对应；
  服务日志也只显示从空版本开始迁移。具体失败操作仍未确定。
- 完整续测资料及脚本：`/tmp/venus-readlog143-20261031/`；
  `apply-hfs-delta.py` 已成功执行，**不得原样重复执行**（原值已改变）。
  原始快照还以只读方式挂载在 `/dev/disk13`、
  `/tmp/venus-readlog143-20261031/mnt-original`。修复副本已卸载。

- 手机已恢复 b 槽 Lineage `vendor_boot` 并进入 Recovery。ADB 重连后，
  已两次只读提取 userdata 尾部 4,198,400 字节，内容完全一致；
  SHA-256 `0e78d0f865ebac4b4f3f123b43e9e8af97bfc7c932aa2e9fb283b8608a45464f`。
  日志为 162,067 字节，flush 59，未环绕；目录
  `/tmp/venus-readlog143-20261031/`。这次终于取得了真机持久日志。
- **黑屏直接原因已确认**：console 第 974 行 `SWEET FB: display off`；
  此后 SpringBoard PID 26 与 backboardd PID 56 继续被采样，未见内核
  panic。0079 的 off 路径逐步清黑 framebuffer，与用户观察的渐暗一致。
  但锁屏/桌面仍未完成，不能将保持亮屏当作启动修复。
- **SpringBoard 当前阻塞已符号化**：5 次主线程样本都在
  `SBLockdownManager::_setupActivationState -> MAEGetActivationStateWithError
  -> MadGate::getActivationState -> NSXPC 同步等待`。符号证据位于
  `/tmp/venus-sb-symbols/main-thread-complete.json`，使用同版 20H392 的
  dyld 局部及导出符号。它已经不是早期 DataMigration 的 semaphore 栈。
- `mobileactivationd` 共崩溃 55 次，PC−mh 均为 `0x1bf3bc`。
  它自己的 `performMigration`（`0x10001ab98`）返回失败后，main 经
  `0x100050668` 进入 `Migration failed.` trap；发生在提供 XPC 服务及
  后续通用 DataMigration 调用之前。需要手机自身的服务日志判断具体
  NSError，不能仅凭此重写迁移完成/激活状态。
- **同时发现 HFS 损坏**：日志有释放未分配块的告警（包括
  `<2962347,1>`、`<2996850,5>`、`<2935514,8>`）。实机卷头 attributes
  `0x80004000` 含 `kHFSVolumeInconsistentMask`，裸 HFSX 长度
  16,835,895,296 字节。完整快照与修复结果见本节开头。
  尚未对损坏与迁移失败作因果断言。

## 前一轮实测（2026-10-31，0143 + 关闭 console 覆盖试验）

- **当前启动的镜像**：`/tmp/venus-display143/vendor_boot143-display.img`，
  SHA-256 `e827c1f9ac052aeafffc5ccc8a2dc34fb0836fd132d5da2a1fdba083693e4312`。
  相比迁移日志版，payload **仅在 0x48 的 cmdline 字段新增
  `sweetfb_noconsole=1`**。9 个内核段、ADT、3 份诊断 plist 全部未变；
  cmdline 长度 498，vendor 解包、容量与哈希校验通过。
  2026-10-31 已确认手机在 fastboot，刷 `vendor_boot_b`、激活 b、启动
  原 handoff shim 全部 OKAY；**等待实际画面，不能据此声称桌面成功**。
- 新原图 `IMG_9516.HEIC` 显示 `SMP --- sample 16`、SpringBoard PID 26、
  backboardd PID 56、datamigrator exec 和 UFS I/O。按当前采样器
  90 秒首次、此后 120 秒间隔，名义运行时间约 33.5 分钟。
  图中未见内核 panic；也没有此次迁移成功的确认。SpringBoard 主线程
  去 slide 的 PC 已变为 `0x1c2611030`，与先前迁移等待栈不同。
- **为何做关闭覆盖试验**：0067 / SweetFramebuffer 明确默认允许日志覆盖
  GUI；首次 swap 后 `sweetfb_noconsole=1` 设置 `sweet_console_muted`。
  持久日志仍继续，panic 仍画屏。当前不能判断日志下是否已有桌面。
  所有记录在 `/tmp/venus-photo9516/` 和 `/tmp/venus-display143/`。

- **补库后已出现苹果标志，尚未进入锁屏/桌面**。用户 `IMG_9507.MOV`
  及照片显示 backboardd 和 SpringBoard（PID 26）有活动线程，新画面未见
  先前的 libobjc 缺库错误；仍有 `mobileactivationd` 反复 SIGTRAP。
  对照原始同版本二进制，错误 PC 去掉主程序 slide 后为 `0x1001bf3bc`
  (`brk #1`)，对应 **`Migration failed.`**，不是新的内核 panic。
  SpringBoard 等待栈前几帧与 Apollo 的迁移等待记录一致，仍需具体日志确认。
- **上一轮迁移日志版**：
  `/tmp/venus-migration-diag143/vendor_boot143-migration.img`，SHA-256
  `de7d61431082544aa56ab735801725492f4d2b99d204eeabecbe63b7cee0437e`。
  内核与高位 RAM 不变；只在 3 份 plist 中为 5 个服务打开
  `OS_ACTIVITY_DT_MODE=YES`，`sweetnull` 收集迁移服务输出，
  `sweetiolog=-` 关闭重复 registry 查询日志。没有修改迁移/激活逻辑。
  先前补入的库保留在 root。镜像已校验并刷 `vendor_boot_b`、激活 b、
  boot 原 handoff shim；后续 `IMG_9516.HEIC` 反馈见本节开头。

- **最新视频已越过先前停在 panic 屏的阶段**：`IMG_9504.MOV` 中 XNU
  持续输出用户态日志，SpringBoard 等服务反复因
  `/usr/lib/libobjc-trampolines.dylib` 缺失而 abort，被 launchd 重新拉起。
  这段视频未见原 UFS panic，但不能据此宣布长期稳定或桌面成功。
- 已从同一份 iOS **16.7.16 / 20H392** 的 OS/App Cryptex 找到 19 个
  根目录映射遗漏（含 objc/ffi trampolines、libstdc++ 和 Safari 服务）。
  现有 0120–0123 支持 `/sweet-files` 启动前写入，不需增加内核补丁。
  `tools/mkadt.py` 只新增 19 个精确写入路径许可，不开放整棵系统目录。
- **上一轮已实测的补库镜像**：
  `/tmp/venus-cryptex-repair143/vendor_boot143-cryptex.img`，SHA-256
  `b44ad2895fe2e5f910cc7c195d4a473ba31005336dd2837a0686022a9bddb251`。
  19 个源文件/ADT 字节哈希、root 属主、权限、vendor 解包和段表均通过校验；
  9 个内核段、cmdline、高位 RAM 配置与上一轮一致。已刷 `vendor_boot_b`、
  激活 b、启动原 handoff shim；照片已证明启动行为推进并出现苹果标志，
  尚未对手机上全部 19 个文件逐一回读。
  `receipt.json`、`files.txt`、`prepare.py`、`verify.py` 均在该目录。

- **0142 换成 `buf_map_range` 后仍然 panic**。用户照片 UUID 与 CI 内核
  `4755ADE1-742F-3C66-B6B3-2E141183F32F` 匹配；`memmove+0x58` 的 store 出错，
  flags=`0xc3`、count/want=`0x20000`，在复制到 `0x10000` 时发生外部中止。
  不回 fastboot 不能证明启动成功，可能只是停在 panic 屏；尚未验证 SpringBoard UI。
- **发现 ADT 内存范围错误并修正**：实测 DT 的 `[0xc0000000,0x280000000)`
  内有 `removed_region`、splash 和 dfps 保留区。`tools/mkadt.py --venus`
  现在只暴露 `[0x100000000,0x27ff00000)`；PRAM 仍在 `0x27ff00000`。
  新范围已对照 23 项固定保留记录及动态池低于 4 GiB 的分配限制验证。
  新视频未重现旧 panic；其长期稳定性仍待继续真机验证。
- **0143 是诊断补丁**：遇到同类外部中止时，原始 panic string 增加
  `VENUS143 va=... pa=...` 和 `PA prev=... x0=... x1=...`，无需重启后读 PRAM。
  多次 PRAM readback 全零，旧 0138 流程不再作为可靠证据通道。
- CI run **41159917002**（`f72d542`）build 绿；已验证的 runner 是
  **macOS-15 / Xcode 16.0**，workflow 默认也已改为 macOS-15。
  本机仍不编译 XNU、不安装 Xcode。validate 红仍是既有 advisory。
- 最新镜像 `/tmp/venus-evidence143-high/vendor_boot143-high.img`，SHA-256
  `8966805fe6de0af57fcc794a72761ed218880bd251f064824e2d32b5429f2dd8`；
  kernel UUID `0C41F86D-7A44-3622-9DE1-855A7BFEC53A`。
  它是本轮视频所测的基线镜像，最新补库镜像见本节开头。
  `/tmp/venus-ci-out5/vendor_boot-ci5.img` 当前同此版本；0142 旧证据留在
  `/tmp/venus-evidence142/`。以下 0138 路径和结论保留为历史，以本节为准。

---

## 0. 一句话现状

iOS 16 的 root 文件系统（HFSX）已经能在 Mi 11 上跑起来（launchd + SpringBoard 已启动过），
XNU 内核已由 **GitHub Actions CI** 从我们自己的 137+ 补丁序列稳定构建；
现在卡在 **UFS 驱动在 cluster I/O（聚集读）路径上的外部中止 panic**（`cluster_io → buf_strategy → sweet_ufs_strategy → memmove`）。
显示子系统的 Apollo 寄存器探测（补丁 0125）是真阻塞，已用启动参数 `sweetfb_probe=0` 绕过（无需重编内核）。

---

## 1. 关键事实（别重复踩）

| 事实 | 说明 |
|---|---|
| ABL 只把 **vendor_boot 分区的 ramdisk** 当 `/chosen` initrd | boot.img 的 ramdisk 被忽略（实测 `GZIP 00000000ADC6C000`）。payload 必须打进 vendor ramdisk |
| 设备跑在 **EL1** | EL1 物理定时器寄存器（`CNTP_CTL_EL0`）在 venus 上 **未定义** → 早期 panic `str=d51be228`；补丁 0136 跳过物理定时器掩码是正确修复 |
| GICv3 在 0x17a00000 / 0x17a60000 | 虚拟定时器 PPI 27 (0x1B) 在 EL1 可用（已验证 `hppi/last=0x1B`） |
| 启动镜像必须用 **Boot Header v3** | v2 容器会 `Booting OKAY` 但设备卡在 fastboot |
| `Load Error` 不是镜像问题 | 是 `slot-unbootable:b:yes` / `slot-retry-count:b:0`；修法：`fastboot reboot bootloader` + `fastboot set_active b` |
| payload 的 cmdline 字段在文件偏移 **0x48**（608 字节） | 写到 0x50 会覆盖段表 seg0 的 vmaddr → shim 报 `bad payload segment` |
| payload 结构 | `SWEETXNU` magic, ver=1, nsegs, virt_base, entry, adt_off/size, kernel_end, phys_base, mem_size, cmdline[608], 段表在 0x2a8（每段 32 字节：vmaddr, vmsize, file_off, file_size） |
| 段必须满足 `vmsize >= file_size` | 否则 loader 拒绝 |
| 显示 probe 补丁 0125 | `sweet_fb_probe()` 读 Apollo MDP（0x0ae01000，DPU 6.0 布局）；venus 上跑完 `probe CTL5` 就黑屏重启。**启动参数 `sweetfb_probe=0` 可关闭**（`PE_parse_boot_argn`，level 0 = skip） |
| 当前 panic | `_memmove+0x48` ← `_sweet_ufs_strategy+0x29c`，esr=0x96000010（同步外部中止），调用链 `_cluster_io+0xa40 → _buf_strategy+0x238 → sweet_ufs_strategy → memmove`（读路径：`memcpy(vaddr+done, bounce+skip, want)`，vaddr 来自 `buf_map`） |
| XNU 的 `buf_map`（bsd/vfs/vfs_bio.c） | 非 `B_CLUSTER`：返回 `b_datap`；`B_CLUSTER`：`ubc_upl_map(upl) + b_uploffset`（legacy 模式，映射整个 UPL） |
| decmpfs | macOS `tar`/`cp`/`ditto` 会保留压缩；`rsync`（无 `-X`）和 `COPYFILE_DISABLE=1 cp` 会展开。重建 root 用 `rsync -rltpH` + `COPYFILE_DISABLE=1` |
| root fs 要求 | dyld shared cache 必须 **uid 0**（否则 `owned by uid=501 instead of 0`）；CSR `lp-sip0=0x6f` 允许未签名 cache；需要 `systembag.kb`（`<data>U1dFRVQ=</data>`）+ `_logd`(272) 目录带 `.migrated` |
| 挂载 root 镜像 | 必须 `hdiutil attach -owners on`（默认 noowners 会让 chown 静默无效）；刷入的镜像必须是 **裸 HFSX**（偏移 1024 处 `HX\x00\x05`），从 dmg 取 Apple_HFS 分区（offset 409640 sectors, size 32882608）再 `img2simg` |
| CI 的 ath11k 对象 | 必须 `-g0` 编译（`tools/mk-ath11k.sh`），否则链接报 `core.c: failed to resolve types` |
| CI 的 validate 作业 | 跑在 Ubuntu（GNU patch），会误判纯新增补丁；`.github/workflows/xnu.yml` 里 build **不再 `needs: validate`** |
| CI run 可能是红的但构建成功 | 只看 `build` job 是否绿；validate 失败不影响产物 |

---

## 2. 仓库与 CI

- 主仓库（本地）：`/Users/xhf/Documents/ChatGPT/小米手机刷机IOS/venus-ios-port/`
  - `xnu/patches/0001..0138` 补丁序列（138 个；0137 = UFS 诊断，0138 = UFS 面包屑，**0138 目前上下文需要按 buildtree 里的真实文件修正**）
  - `shim/`（loader.c, start.S, shim.c, build-clang.sh）
  - `tools/`（mkpayload.py, mkadt.py, mkbootv3.py, mkminimalvendorboot.py, build-venus-payload.sh）
  - `NOTES.md`（全部实测证据日志）、`docs/venus-porting-status.md`、`docs/venus-root-plan.md`
- **CI 构建仓库**：`https://github.com/xhf0713/venus-xnu-build`（private；内容 = aTechGeekDev/ios-apollo 的完整树 + 我们的补丁）
  - workflow：`.github/workflows/xnu.yml`，`runs-on: macos-14`（Xcode 15.0.x，必备）
  - 触发：push 到 `main`（改 `xnu/patches/**` 或 `tools/mk-ath11k.sh` 会自动触发），或
    `gh workflow run xnu.yml -R xhf0713/venus-xnu-build -f macos_version=13.5 -f kernel_config=DEVELOPMENT -f machine_config=SWEET -f keep_going=true`
  - 状态：`gh run list -R xhf0713/venus-xnu-build --workflow=xnu.yml --limit 3`
  - 构建约 **4.5 分钟**
- GitHub 账号 `xhf0713`（token scopes: gist, read:org, repo, workflow）。**用户没有 Apple 开发者账号也不需要**。
- 网络：走用户 Mac 上的 FlClash 代理（fake-IP 198.18.0.0/15，HTTP 端口 7890），**对 GitHub 时通时断、带宽常只有 20–150 KB/s**。

### 下载 CI 产物（重要技巧）
60 MB 的 `xnu-kernel` artifact 在这种网速下下不动。用 **HTTP Range 只取 zip 里的内核条目**：
```bash
/tmp/xiaomi-ios-research/get-kernel-chunks2.sh        # 旧 run id 写死在脚本里，改 RUN 即可
```
脚本逻辑：`gh api .../artifacts` 拿 archive_download_url → `curl -sSI` 取 302 Location（Azure blob 签名 URL，**4 分钟就过期**，脚本会自动刷新）→ Range 取 zip 尾部 64KB 读 EOCD → 取中央目录 → 定位 `kernel.development.sweet` 条目 → 256KB 分块拉取该条目（6.78MB）→ zlib 解压。
更省事的全自动版本：`/tmp/xiaomi-ios-research/ci-iterate.sh`（等最新 run → 下载内核 → 建 payload → 加 `sweetfb_probe=0` → 打 vendor_boot）。

---

## 3. 设备操作（每轮实验）

```bash
# 0) 设备必须在 fastboot（崩溃后需手动：长按电源 12s → 音量下+电源）
fastboot devices

# 1) 刷 payload 的 vendor_boot（A/B slot b）
fastboot flash vendor_boot_b /tmp/venus-ci-out4/vendor_boot-ci4.img
fastboot reboot bootloader
fastboot set_active b

# 2) 启动 shim（v3，小镜像，只做 handoff）
fastboot boot /tmp/xiaomi-ios-research/venus-handoff2/shim-v3-small.img

# 3) 观察屏幕（会打印内核日志），崩溃后：
#    重启到 fastboot，boot 面包屑/PRAM 转储 shim，拍照
fastboot boot /tmp/venus-pram2/pram2-small.img        # 打印 /pram 与 UFS 面包屑环
```
其它常用镜像：
- 还原 Android/Recovery：`fastboot flash vendor_boot_b /tmp/xiaomi-ios-research/lineage-b/vendor_boot_b.img`（sha256 a8a46e52…）
- pram 转储：`/tmp/xiaomi-ios-research/venus-pram/pram-v3-small.img`
- 修复 `Load Error`：`fastboot reboot bootloader && fastboot set_active b`

---

## 4. 已打通的里程碑

1. fastboot 临时启动流水线可复现（shim → XNU → ADT → payload）。
2. EL1 定时器问题修复（0136），XNU 不再早期 panic。
3. root fs（iOS 16 HFSX）可挂载，launchd + SpringBoard 跑起来（用公开内核的旧 payload）。
4. **CI 内核构建**：137 补丁 + venus 门控（0135）+ 定时器修复（0136）+ UFS 诊断（0137）→ 构建成功（4m26s）。
5. 显示 probe 阻塞定位并用 `sweetfb_probe=0` 绕过；绕过内核跑到 ~54s 后在 UFS cluster 读 panic。

---

## 5. 当前唯一阻塞点与下一步

**阻塞**：`sweet_ufs_strategy` 读路径 `memcpy(vaddr + done, bounce + skip, want)` 触发外部中止。
- 该 buffer 来自 `cluster_io`（聚集读），很可能带 `B_CLUSTER`（`buf_map` 走 UPL 映射），也可能带 `B_PHYS`/`B_PAGEIO`。
- 需要知道崩溃那一刻 `buf->b_flags / b_bcount / b_upl / b_uploffset / b_data` 的真实值。

**已准备好的观测方案（补丁 0138，已用真实源码修正，CI 构建已绿）**：
`xnu/patches/0138-venus-ufs-breadcrumb.patch` 让驱动把每个 I/O 块的
`seq, flags, off, count, done, want, vaddr` 写进**物理地址 0x27fe00000** 的 64 条环形记录（magic `SWEETUFS`）；
对应的 shim（`/tmp/venus-pram2/pram2-small.img`，源码 `shim/shim.c` 的 `dump_breadcrumbs()`）会在重启后把最近 6 条打出来：
```
BCMAX seq=...
BC   seq=.. fl=..        (b_flags)
BC2  cnt=.. done=..      (b_bcount / 已拷贝字节)
BC3  want=.. va=..       (本次拷贝长度 / buf_map 返回的地址)
```
**0138 已修好**：用 buildtree（artifact `xnu-buildtree`，已下载解压在 `/tmp/bt/`）
里的真实 `xnu/bsd/dev/sweet_ufs.c` 生成，CI run **41078851581** 构建绿（`✓ build in 4m42s`），
补丁已推到 `xhf0713/venus-xnu-build` 的 main。
现成镜像：`/tmp/venus-ci-out5/vendor_boot-ci5.img`（含 0138 + `sweetfb_probe=0`），
面包屑转储 shim：`/tmp/venus-pram2/pram2-small.img`。
（make 新镜像：`/tmp/xiaomi-ios-research/pack-run.sh <run-id>`。）

**拿到 breadcrumb 后的修法方向**（按可能性排序）：
1. `B_CLUSTER` 时 `buf_map()` 的 UPL 映射范围/偏移不对 → 改用 `buf_map_range(bp, &vaddr)`（新 API）或自己 `ubc_upl_map` + 只在 `b_uploffset..b_uploffset+b_bcount` 内拷贝；
2. cluster buffer 的 `b_real_bp`/`b_datap` 路径返回了无效地址 → 拷贝前校验 `vaddr` 是否在内核地址范围；
3. 驱动自己的 bounce/`dma_sync` 把某些页 cache 状态弄坏 → 读路径加 `invalidate_dcache64`（当前 0069 的 `ufscache` 逻辑）；
4. 兜底：把 cluster I/O 的请求拆成 ≤ `BOUNCE_SIZE` 且按 `UFS_BLOCK` 对齐的单块，绕开 UPL（先用 breadcrumb 确认是不是只在大请求时崩）。

---

## 6. 常用命令速查

```bash
# 构建内核（push 自动触发；或手动 dispatch）
cd /tmp/venus-build-repo && git add -A && git commit -m "..." && git push

# 等构建 + 下内核 + 打包（全自动）
/tmp/xiaomi-ios-research/ci-iterate.sh

# 手动打 payload（内核 → payload → vendor_boot）
cd "/Users/xhf/Documents/ChatGPT/小米手机刷机IOS/venus-ios-port"
tools/build-venus-payload.sh <kernel> /tmp/xiaomi-ios-research/lineage-b/boot_b.img /tmp/out
python3 tools/mkminimalvendorboot.py /tmp/xiaomi-ios-research/lineage-b/vendor_boot_b.img /tmp/out/SWEETXNU.payload /tmp/out/vendor_boot.img

# 改 cmdline（务必 0x48，不是 0x50）
python3 - <<'PY'
d=bytearray(open('/tmp/out/SWEETXNU.payload','rb').read()); C=0x48; L=608
cur=bytes(d[C:C+L]).split(b'\0')[0]; new=cur+b' sweetfb_probe=0'
d[C:C+L]=new+b'\0'*(L-len(new)); open('/tmp/out/p2.payload','wb').write(d)
PY

# 编译 shim
./shim/build-clang.sh /tmp/shimout
SHIM_CFLAGS=-DSHIM_HANDOFF_ONLY ./shim/build-clang.sh /tmp/shimhandoff
python3 tools/mkbootv3.py /tmp/xiaomi-ios-research/lineage-b/boot_b.img /tmp/shimout/Image /tmp/shimout/shim.img

# 符号化 panic（内核是 Mach-O，text 基址 0xfffffe0007004000）
/opt/homebrew/opt/llvm/bin/llvm-nm -n --defined-only <kernel> | sort
```

---

## 7. 环境备忘

- 主机：macOS 27.2，Xcode 只有 CommandLineTools（**不能本地编 xnu-8796**，必须 CI）。
- 关键产物目录（不在 git 里）：
  - `/tmp/xiaomi-ios-research/venus-handoff2/`（shim-v3-small.img、各种 vendor_boot）
  - `/tmp/xiaomi-ios-research/lineage-b/`（boot_b.img / vendor_boot_b.img 模板，vendor_boot_b.img sha256 a8a46e52…）
  - `/tmp/xiaomi-ios-research/ios-root-macos/ios16-root.img.dmg`（原始 root）、`ios-root2.sparseimage`、`ios-root2-bare.simg`
  - `/tmp/xiaomi-ios-research/venus-pram/`（pram 转储 shim）、`/tmp/venus-pram2/`（面包屑 shim）
  - `/tmp/venus-build-repo/`（CI 仓库本地克隆）、`/tmp/kernel-ci.sweet`、`/tmp/venus-ci-out4/`
- 设备序列号：`7bede822`；USB 偶发 bulk-write 失败（`e00002ed`）→ 换线/换口。
- 用户偏好：中文汇报、表格/要点、诚实评估可行性；凌晨已连续多轮，尽量减少他的物理操作（只有在需要拍照/重置时才找他）。

---

## 8. 给 Codex 的第一件事

1. 下载/解压 buildtree（`get-buildtree.sh`，或等 `/tmp/buildtree.tgz` 完成），取出 `xnu/bsd/dev/sweet_ufs.c`；
2. 用它修正 `0138-venus-ufs-breadcrumb.patch` 的两个 hunk（helper 放在 `dma_clean()` 之后；调用点放在 `void *bounce = ...` 之后、`if (rd) {` 之前）；
3. push 到 `xhf0713/venus-xnu-build` → 等构建绿 → `ci-iterate.sh` 出镜像；
4. 刷入、启动、崩溃后重启、boot `pram2-small.img`，读 breadcrumb；
5. 按 §5 的方向改驱动，重复 3–4，直到越过 UFS panic。
