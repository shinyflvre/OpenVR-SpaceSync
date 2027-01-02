<img width="1454" height="849" alt="Screenshot 2026-08-27 092708" src="https://github.com/user-attachments/assets/b02dc130-7f84-4ab7-bef0-c6c14b4dece0" />


# SpaceSync

> **说明：** OpenVR-SpaceSync 是 Nyabsi 的
> [OpenVR-SpaceOverride](https://github.com/Nyabsi/OpenVR-SpaceOverride) 的修改版 (Copyright (C) 2026 Nyabsi,
> AGPL-3.0)。对原作品的修改由 Shinyflvres 从 2026-08-23 开始进行。
> 改动内容见 [NOTICE.md](NOTICE.md)。许可证仍为 AGPL-3.0，见 [LICENSE](LICENSE)。

SpaceSync 让你的 Lighthouse 设备（Vive/Tundra 追踪器、Index 手柄、基站）与 SLAM 头显（Galaxy XR、Quest、Pico、Pimax，以及任何通过 Virtual Desktop、Steam Link、ALVR 等串流的头显）保持对齐。头显上的追踪器，或者头显自带的摄像头，会告诉驱动两套追踪系统之间的关系，所以用久了也不会越飘越远。

本项目是 Nyabsi 的 [OpenVR SpaceOverride](https://github.com/Nyabsi/OpenVR-SpaceOverride) 的分支，而 SpaceOverride 又源自 pushrax 的 [OpenVR SpaceCalibrator](https://github.com/pushrax/OpenVR-SpaceCalibrator)。非常感谢两位。

> 目前是测试版。我自己的配置是 Galaxy XR 加 Virtual Desktop，头上一个 Vive Tracker 3.0，身上三个追踪器，两个 Index 手柄，四个基站。也在 Quest Pro、Quest 3 和 Pico 4 上测试过。如果你用的是别的设备，欢迎告诉我效果如何。

本文为翻译版，最新内容以[英文 README](README.md) 为准。

## 目录

* 语言
  * [English](README.md)
  * [한국어](README.ko.md)
  * [日本語](README.ja.md)
  * [简体中文](README.zh-CN.md)
* [模式](#模式)
* [与其他工具的比较](#与其他工具的比较)：Calcium、Space Calibrator 2.0 和 LHSync
* [需要什么](#需要什么)
  * [Light Sync 支持的头显](#light-sync-支持的头显)
* [安装](#安装)
  * [在 Galaxy XR 或 Quest Pro 上使用 Light Sync](#安装到-galaxy-xr-或-quest-pro)
  * [在 Pimax Dream Air 上使用 Light Sync](#安装到-pimax-dream-air-slam)
* [校准](#校准)
* [故障排除](#故障排除)
* [Light Sync 的原理](#light-sync-的原理)
* [编译](#编译)
* [致谢与许可证](#致谢与许可证)

## 模式

**头显主导 (HMD Driven)** 是我推荐的模式。头显继续使用自己的 SLAM 位姿。头部追踪器只用来测量 SLAM 空间和 Lighthouse 空间之间的偏移，然后把这个偏移应用到所有 Lighthouse 设备上。只需校准一次，不会漂移。头显重新居中时，追踪器只会跳一下，然后恢复正常。

**Light Sync 主导 (Light Sync Driven)**（测试版）做的是同样的事，但头上不用戴追踪器，也不用校准。头显的追踪摄像头能看到基站的光，SpaceSync 由此算出偏移。支持 Galaxy XR、Quest Pro 和 Pimax Dream Air，见[头显列表](#light-sync-支持的头显)和[详细说明](#light-sync-的原理)。

**Lighthouse 主导 (Lighthouse Driven)** 就是 SpaceOverride 的做法。驱动丢弃头显自己的位姿，改用头部追踪器加上校准好的偏移来计算。如果你的串流软件会原样显示 SteamVR 渲染的画面，这个模式很好用。如果它用头显自己的追踪做重投影，那么追踪短暂中断后，整个世界可能会一直歪几度，视野边缘还会出现黑边。Galaxy XR、Vive Pro 和 Pico 4 更适合用头显主导。

**头显主导＋无追踪器 (HMD Driven + No Tracker)** 是两者都没有时的备选。把手柄或追踪器贴在头上校准一次，再放回去。之后没有任何东西在测量偏移，所以会漂移。设置里的保持对齐 (Stay Aligned) 会跟随重新居中，并借助腰部追踪器减缓漂移，但代替不了头部追踪器。玩一小时 Beat Saber 没问题，在 VRChat 里待一整晚就不行了。

头显主导和 Lighthouse 主导共用同一份校准，切换时不用重新校准。

## 与其他工具的比较

**Calcium** 故意修正得很慢，所以大幅重新居中之后，可能要一分多钟才能重新对齐。SpaceSync 通常只要 0.1 秒左右。它还会补偿追踪器和手柄的延迟。

**Space Calibrator 2.0** 会随时间漂移，精度也差很多。在我的模拟中，同样的动作、同样戴着头部追踪器，它的手部位置偏了 6 到 9 厘米，SpaceSync 保持在 1 厘米左右。

**LHSync** 和 Light Sync 一样使用头显的摄像头。我和另外两个人一起测试了两者，Light Sync 的精度大约是它的四倍。Light Sync 还支持 Galaxy XR 和 Pimax Dream Air。

## 需要什么

* 一套 Lighthouse 设备

* 一台能自己定位的头显（SLAM）。PICO Connect、Virtual Desktop、ALVR、Steam Link、VIVE Hub 以及 DisplayPort 头显（Pimax、PSVR2、Reverb G2）应该都能用

* 一个牢固安装在头显上的追踪器。Vive Tracker 3.0 效果很好。Tundra 在 Lighthouse 主导下会抖动，但在头显主导下没问题

### Light Sync 支持的头显

Light Sync 不需要头部追踪器，但需要以下头显之一：

* **Samsung Galaxy XR：** 用 KernelSU 获取 root，并安装 SpaceSync 应用

* **Meta Quest Pro：** 用 Magisk 获取 root，并安装 SpaceSync 应用

* **Pimax Dream Air (SLAM)：** Windows 和 Pimax Play，不需要 root，也不需要应用。目前只用录制的数据测试过

* **Pimax Dream Air SE (SLAM)：** 和 Dream Air 一样，但还没有人试过

其他 SLAM 头显都可以用头部追踪器加头显主导模式。

SpaceSync 不会帮你 root 头显，需要事先完成。Galaxy XR 和 Quest Pro 还必须和电脑在同一个网络里。

至少需要两个基站，2.0 或 1.0 都行，而且头显要时不时能看到它们。1.0 的支持是新加的，只在模拟中和用三个基站的录制数据测试过。如果你只有两个 1.0 基站，在 SpaceSync 寻找基站时请拿着或戴着一个被追踪的设备。两个基站在摄像头里看起来一模一样，只有这样才能分清。

## 安装

关闭 SteamVR，运行[发布页](https://github.com/shinyflvre/OpenVR-SpaceSync/releases)里的 `SpaceSync_Installer.exe`，再重新启动 SteamVR。请关闭 Space Calibrator、Calcium 和 LHSync，否则它们会争抢同一批设备。

有头部追踪器的话，现在就可以[校准](#校准)了。要用 Light Sync 请继续往下看。

### 安装到 Galaxy XR 或 Quest Pro

头显应用已经包含在 SpaceSync 里。USB 线只需要用一次。

1. 在头显上打开开发者模式和 USB 调试。
   * Galaxy XR：在设置里连续点击版本号七次，之后开发者选项里会出现 USB 调试开关。
   * Quest Pro：在手机的 Meta Horizon 应用里打开开发者模式。

2. 用线把头显连到电脑。戴上头显，在弹出提示时允许 USB 调试。

3. 在电脑上的 SpaceSync 里打开**设置**，选择 **Light Sync 主导**。会打开一个窗口，带你一步步完成。点击**安装**。如果看到的是**查找头显**，就先点它。SpaceSync 会从 Google 下载 adb，它需要 adb 才能和头显通信。

4. 戴上头显并启动 SteamVR，Light Sync 只在 SteamVR 运行时有效。然后在 SpaceSync 应用里按**开始**，KernelSU 或 Magisk 询问时允许 root 权限。Magisk 只等十秒。如果错过了，在 Magisk 应用的超级用户里打开 SpaceSync，再按一次开始。

5. 两边会显示相同的六位数代码。在头显上确认。

这样就好了，可以拔掉线。以后 SpaceSync 会自己通过网络连接。

**不用线：** 在头显的开发者选项里打开无线调试，点击**使用配对码配对设备**。SpaceSync 会发现它并询问代码，之后就能点击**安装**。如果什么都没出现，请用线。

**手动安装：** 应用是 SpaceSync 安装目录里的 `headset\SpaceSync.apk`，目录通常是 `C:\Program Files\SpaceSync`。用 SideQuest 或 `adb install -r SpaceSync.apk` 安装。

**更新：** 更新了电脑上的 SpaceSync 之后，如果头显上的应用与之不同，请连接头显并再次打开同一个窗口，那里会显示**更新**而不是安装。不用重新配对。

Quest Pro 的支持是新加的，测试还不多。

### 安装到 Pimax Dream Air (SLAM)

1. 打开 Windows 设置，进入**隐私和安全性 > 摄像头**，允许桌面应用使用摄像头。这款头显的追踪摄像头像网络摄像头一样连接在电脑上。

2. 启动 Pimax Play 和 SteamVR，然后打开 SpaceSync。

3. 打开**设置**，选择 **Light Sync 主导**。头显上不用安装任何东西，也不用配对。

如果你用 Index 手柄，请不要打开 Pimax 手柄，否则 Index 手柄不会出现在 SteamVR 里。

## 校准

Light Sync 不需要校准。戴上头显，环视房间，等到圆圈显示已对齐就行。

其他模式的步骤：

1. 把追踪器装在头显上。它不能移动，一旦移位就要重新校准。

2. 打开 SpaceSync（桌面窗口或 SteamVR 面板），点击大圆圈。

3. 如果有多个追踪器，它会先让你动一动头，以便找出装在头显上的那个。想跳过这一步，就在开始前从圆圈下方的列表里选好追踪器。晃一晃追踪器，对应的条目就会亮起。在头显主导＋无追踪器模式下，列表里也会有手柄。

4. 跟着向导看：左、正前、右、正前、上、正前、下、正前。动作要平稳，慢慢来。熟练之后可以比向导更快。

5. 完成。配置会自动保存，驱动会在后台继续运行，重启 SteamVR 后依然有效。

如果效果不对劲，在设置里选更慢的校准速度再来一次。一般用慢速就好。

## 故障排除

想知道画面刚才为什么动了一下，可以打开**日志**标签页。游戏过程中日志会持续更新，搜索会查找整个文件。**复制**会复制最新的 5,000 行，搜索时只复制匹配的行。提交 [issue](https://github.com/shinyflvre/OpenVR-SpaceSync/issues) 时，请把这些内容粘贴到文本文件里并作为附件上传。

文件本身可以通过**打开文件夹**找到，就是 SteamVR 文件夹里的 `spacesync_driver.log`，通常在 `C:\Program Files (x86)\Steam\steamapps\common\SteamVR\`。

### 常规

**SpaceSync 驱动未加载。** SteamVR 必须在运行，并且要在 SteamVR 设置 > 启动/关闭 > 管理插件里启用 SpaceSync。

**驱动与应用的版本不一致。** 重启 SteamVR。如果还是这样，再运行一次安装程序。

**追踪短暂中断后画面歪了、出现黑边、手不在面前。** 切换到头显主导。

**快速转头时追踪器会晃。** 停一秒就会稳定下来。对齐是取头部动作平缓时几秒钟的平均值。

**手柄跳一下又回到原位。** 头显重新居中或重新定位时属于正常现象，这是对齐在跟上（日志里的 `Drift jump compensated`）。

**头显没有重新居中，但所有东西都跳了。** 多半是 SteamVR 移动了基站位置。打开锁定基站。用 OpenHouse 的话不需要，它自己会处理。

**追踪器抖动或者跟不上。** 两者都在平滑标签页里调。抖动的话从 25 % 左右开始比较合适，调得更高也会增加延迟。延迟补偿默认是 40 %。

**提示头部追踪器可能移位了。** 小的移位驱动会自己修正。超过几度或几厘米时就会出现这个提示，重新校准最彻底。

**基站标签页里看不到我的基站。** 电源控制需要蓝牙 LE，而且只支持 2.0。Oyasumi 之类的工具也可能占用它。

### Light Sync

**头显显示“未找到电脑”。** 启动 SteamVR。负责查找的是驱动，只开着 SpaceSync 窗口是不够的。如果 SteamVR 已经在运行，请检查两者是否在同一个网络里。

**已经连接，却显示“正在等待头显”。** SteamVR 没有收到头显的位姿。戴上头显并开始串流。如果你有两台头显，请确认串流软件连接的是正在运行 SpaceSync 应用的那一台。

**一直在寻找基站。** 慢慢环视房间，并保持一个手柄或追踪器开机，否则 SteamVR 不知道基站在哪里。紧挨着基站的强光灯也可能把它盖住。

**“基站的位置互不吻合”。** 重新进行 SteamVR 房间设置。

**“头显上的 SpaceSync 版本不一致”。** 连接头显并点击更新。

**“已加载其他对齐程序”。** LHSync 还开着。在 SteamVR 插件里关掉它，然后重启 SteamVR。

**摄像头不可用。** Pimax 请启动 Pimax Play，并检查 Windows 的摄像头权限。其他头显上的 SpaceSync 应用会显示原因，通常是没有 root 权限。

## Light Sync 的原理

基站用红外激光扫过整个房间。肉眼看不到，但 SLAM 头显的追踪摄像头能看到。在曝光时间极短的画面里，每当激光扫到摄像头，基站就会显示为一个小亮点。

头显上的 SpaceSync 应用找出这些亮点，把它们的位置和时间发给电脑。在 Pimax 上由驱动直接读取摄像头。每个 2.0 基站的转速都不同，所以根据亮点出现的时间就能知道是哪个基站。1.0 基站的转速都一样，SpaceSync 只能根据房间里的布局来判断。灯光和反光不符合这种时间规律，会被排除。

SteamVR 已经知道基站的位置。再加上摄像头看到的方向和头显的 SLAM 位姿，驱动就能算出两个空间的关系。之后就和头显主导一样，把偏移应用到所有 Lighthouse 设备上。游戏过程中它会一直测量，看不到基站时就保持最后一次的对齐。

摄像头画面不会被保存，也不会被发送。离开头显的只有亮点数据，经过加密，并且只发给你配对过的电脑。

需要 root 是因为 Android 不允许普通应用访问追踪摄像头。

Light Sync 开启期间，其他模式和锁定基站都会关闭。点击**关闭**会恢复之前使用的模式。

摄像头的读取方式见 [Galaxy XR](App%20Module/GalaxyXR) 和 [Quest Pro](App%20Module/Meta%20Quest%20Pro) 的说明（英文）。想添加其他头显？请看 [LightSyncReadme.md](LightSyncReadme.md)（英文）。

## 编译

需要带 C++ 工作负载的 Visual Studio（自带 CMake 和 Ninja）、Vulkan SDK 和 NSIS。

```
build.bat            配置、编译、复制、生成安装程序

build.bat nopack     只编译和复制

build.bat clean      先清空编译目录
```

版本号在 `build.bat` 开头的 `VERSION` 一行设置，会显示在应用、`spacesync_driver.log` 和安装程序里。

安装程序会生成在 `dev-resources\SpaceSync_Installer.exe`。缺少 Git 子模块时会自动下载。

`build.bat` 还会编译头显应用并放进安装程序。需要的工具见 [App Module/GalaxyXR](App%20Module/GalaxyXR)。没有这些工具也能生成安装程序，但它无法把应用装到头显上。

在 Linux 上运行 `./build.sh`，想直接安装就运行 `./build.sh install`。需要 CMake、Ninja、GCC 13 或更新版本、Vulkan 头文件和加载器、zlib 以及 D-Bus。只支持 SteamVR，并且 Pimax 不能使用 Light Sync。

## 致谢与许可证

* Nyabsi：OpenVR SpaceOverride，本分支的基础。

* pushrax (tach)：OpenVR SpaceCalibrator，校准算法和驱动挂钩的思路。

* bd_、ArcticFox8515 和 hyblocker：证明了用头部追踪器持续校准是正确的方向。

* CreoleVR：QuestLHSync 和 [LHSync](https://github.com/LHSync/LHSync)，证明了头显摄像头能看到基站。Light Sync 的扫描平面公式也来自这里 (MIT)。

* YusufOzmen01：最初的 Quest Pro 版本、基站 1.0 支持和 Linux 版本。

* Loup Vaillant：Monocypher，用来加密头显和电脑之间的连接。

* 字体：Manrope 和 JetBrains Mono，均为 SIL Open Font License。

采用 AGPLv3 许可证，见 [LICENSE](LICENSE)。原项目中直到 `1cc0583`（含）的提交为 MIT，见 [LICENSE.MIT](LICENSE.MIT)。
