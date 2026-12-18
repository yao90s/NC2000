# 文曲星 NC3000 模拟器

[**下载 Windows 完整便携包（44.7 MiB）**](https://github.com/yao90s/NC2000/releases/download/nc3000-20261218-r2/NC3000-20261218-r2-Windows.zip) · [发布说明与校验值](https://github.com/yao90s/NC2000/releases/tag/nc3000-20261218-r2) · [从源码编译](#从源码编译) · [上游项目](https://github.com/wangyu-/NC2000)

`nc3000` 分支在 [wangyu-/NC2000](https://github.com/wangyu-/NC2000) 的基础上加入了文曲星 NC3000 的 **SPCE061A 语音协处理器**模拟。现在可以在英汉词典里听单词发音、在「网络」菜单里播放歌曲，也可以听到华容道的背景音乐。

**2026-12-18 R2**　同步[独立 SPCE061A 模拟器](https://github.com/yao90s/WQX-SPCE061-Emulator/commit/247ed85fc5484818a1904d8813422abf90383f47)的串口边界和定时器修复。无窗口录音现在按实际播放时长处理采样率切换，另有逐点保留 DAC 数据的模式。常规播放继续使用 10 位 DAC 和 60 毫秒预缓冲。

## 快速开始

1. 下载上方的 `NC3000-20261218-r2-Windows.zip`。它包含 32 位和 64 位的图形版及无窗口版、NC3000 完整镜像、283D 版 061 固件、显示资源和 6 个脚本。GitHub 自动生成的 `Source code` 压缩包只含源码。
2. **完整解压到一个新目录**，保留 `app` 子目录，双击 **`01-Start.cmd`**。脚本会自动选择程序位数。旧系统可尝试 `04-Start-32bit.cmd`。
3. 如果出现「闪存中有数据，清除吗」的提示，按 **N** 保留数据。等开机画面出现后按 **Enter** 进入主菜单。方向键选择，**Enter** 确认，**Esc** 返回。

### 核对下载

在 ZIP 所在目录打开 PowerShell，运行 `Get-FileHash .\NC3000-20261218-r2-Windows.zip -Algorithm SHA256`。本版共 46,882,092 字节，校验值应为以下内容。

```text
c99f0686cebc60a3762d60d222ce6ff5cbe53b84f42ae33481285379fb16d28a
```

### 试试声音

| 想听什么 | 手动操作 | 便携包中的自动演示 |
| --- | --- | --- |
| 单词发音 | 按 **F5** 进入英汉词典，输入 `apple`，按 **Enter** 查词，再按 **Page Up** 发音 | `06-Word-Test.cmd` |
| 歌曲音乐 | 按 **F11** 进入「网络」，选择「歌曲音乐」，选中第一首并按 **Enter** | `05-Song-Test.cmd` |
| 游戏配乐 | 主菜单 → 游戏 → 华容道 → 经典关卡 → 第 1 关 | `02-Music-Test.cmd` |

自动演示会从开机开始按固定时间发送按键。请先关闭已运行的模拟器，双击演示脚本后等约 25 秒，期间无需操作。若错过按键，可按表中步骤手动进入。

**保存进度**　启动脚本默认不在退出时写回闪存。需要保留修改时，先备份 `app/roms`，然后在模拟器内按反引号键 <kbd>&#96;</kbd> 打开命令行，输入 `save_flash` 并回车。升级时请保留自己的镜像和存档。

## 相对上游增加了什么

对比基准为上游 [`new_main` 的 321c8ff](https://github.com/wangyu-/NC2000/commit/321c8ffc946ab8afdee56717fcaca11adb69ad45)。本分支沿用上游的主 CPU、存储、显示、文件管理器和其他机型的 SPDS104A 实现。

| 改动 | 对 NC3000 的影响 |
| --- | --- |
| [SPCE061A 核心](dsp061/)与[主机接口](dsp061_bridge.cpp) | 运行 061 固件，模拟 unSP 指令、定时器、中断、串口握手和音频输出。使用 9.65 MHz 主机时钟，在测试镜像上通过第 9 项「SPCE061 检测」。 |
| [串口分帧](dsp061/uart_frame.h)与[侧键扫描](io_new.cpp) | 区分音频数据和休眠命令，修复第一首歌曲播放约一秒后变成噪音、随后静音的问题。保留发音键和复读键的扫描逻辑。 |
| [061 音频输出](dsp061/spce061a.c)与[音频混合](sound.cpp) | 按固件设置的音量播放，DAC 取高 10 位。283D 固件使用 Timer A 锁存 DAC2。按解码时的采样率播完尾音，并在 MS01、A1600 和 S600 解码器等待时跳过重复计算，降低 CPU 占用。 |
| [Windows 构建脚本](build.ps1)与[无窗口测试程序](headless/main_headless.cpp) | 支持 32 位和 64 位构建，可自动按键、导出原始 LCD 数据及 061 音频、检查播放队列。 |

本版在播放前预缓冲约 60 毫秒，缓冲偏低时给 061 补充少量执行时间，减少歌曲从开头就持续卡顿的问题。词典按固件设置的音量播放，默认 11 档可能使部分语音峰值在 061 固件内限幅。如需减轻削顶，可在机内调低音量。

## 从源码编译

### Windows

本仓库默认使用 `nc3000` 分支，`new_main` 用于同步上游。可在 PowerShell 中运行以下命令。

```powershell
git clone --branch nc3000 https://github.com/yao90s/NC2000.git
Set-Location NC2000
```

准备带 GCC、G++ 的 [MinGW-w64 工具链](https://github.com/brechtsanders/winlibs_mingw/releases) 和 [SDL2 2.32.10 的 MinGW 开发包](https://www.libsdl.org/release/SDL2-devel-2.32.10-mingw.zip)。64 位构建使用 x86_64 POSIX 线程版。保留解压后的头文件和静态库，按下列结构整理到同一个目录。

```text
toolchain/
├── mingw64/mingw64/bin/                 gcc.exe、g++.exe
├── sdl2/SDL2-2.32.10/x86_64-w64-mingw32/
│   ├── include/SDL2/                    SDL.h 等
│   └── lib/                             libSDL2.a、libSDL2main.a 等
├── mingw32/bin/                         仅 32 位构建需要
└── sdl2_xp/i686-w64-mingw32/            仅 32 位构建需要，含 include 和 lib
```

如果工具链放在仓库根目录的 `toolchain` 下，直接执行下方命令。放在其他位置时，先用 `$env:NC2K_TOOLCHAIN = 'D:\toolchain'` 指向实际目录，或给脚本传入 `-Toolchain`。脚本用 64 位编译器的位置识别工具链根目录，因此构建 32 位版本时也需保留该目录。32 位兼容版使用 i686 编译器和 SDL2 2.0.22。

```powershell
.\build.ps1                 # 64 位图形版 nc2000.exe
.\build.ps1 -Headless       # 64 位无窗口版 nc2000_headless.exe
.\build.ps1 -XP             # 32 位图形版 nc2000_xp.exe
.\build.ps1 -XP -Headless   # 32 位无窗口版 nc2000_xp_headless.exe
```

日常使用只需编译第一项。程序输出到仓库根目录。其他平台可参考 [CMakeLists.txt](CMakeLists.txt) 和[上游编译指南](https://github.com/wangyu-/NC2000/wiki/How-to-compile)，本次验证环境为 Windows。

### 准备镜像并运行

Git 仓库不包含 ROM 和 061 固件。可将便携包里的 `app/roms` 整个复制到仓库根目录，或使用自己设备的配套镜像。以下是本次验证的文件布局。

| 相对路径 | 字节数 | 内容 |
| --- | ---: | --- |
| `roms/nc3000.nor` | 1,048,576 | NOR |
| `roms/nc3000.nand0` | 33,792 | NAND 第 0 至 63 页 |
| `roms/nc3000.nand` | 69,172,224 | NAND 第 64 页起的其余数据 |
| `roms/dsp/061.dat` | 65,536 | SPCE061A 固件，测试版本为 283D |

在仓库根目录运行，保留 `resource/` 和 `wqxhex.bin`。程序名称沿用上游的 `nc2000.exe`，机型由 `--nc3000` 选择。`--rom` 后填写三份镜像共用的路径前缀，省略扩展名。

```powershell
.\nc2000.exe --nc3000 --rom roms/nc3000 --dsp-fw roms/dsp/061.dat --port 0 --sdl-hint-render-driver software
```

这条命令与便携版一样使用软件渲染并关闭 UDP 监听。若能开机却没有语音和音乐，请检查控制台是否打印了 `[061] firmware loaded`，并确认固件的路径及大小。若开机画面异常，请检查两份 NAND 文件是否配套、页边界是否正确。

### 无窗口回归测试

便携包用户在解压后的 `NC3000/app` 目录打开 PowerShell 即可运行。32 位系统请将程序名换为 `nc2000_xp_headless.exe`。从源码编译时请先执行 `.\build.ps1 -Headless`，再到仓库根目录运行。

以下命令使用上表中的镜像，自动进入「网络 → 歌曲音乐 → 第一首」，运行 36 秒模拟时间。测试使用虚拟音频设备，终端会逐秒显示混音统计。

```powershell
.\nc2000_headless.exe --nc3000 --rom roms/nc3000 --dsp-fw roms/dsp/061.dat --ms 36000 --hold 150 `
  --press 6000 5 6 --press 12000 5 1 --press 13000 0 0 --press 14000 3 1 --press 15000 3 1 `
  --press 16000 3 1 --press 17000 3 1 --press 18000 5 1 --press 19000 5 1 --mix-test
```

`--press` 后依次是按键时刻（毫秒）、矩阵行和列。歌曲稳定播放时，`[mix]` 中的 `starv+ 0` 表示该秒没有缺样。开机及菜单静音期间的累计值不能单独用来判断播放是否卡顿。

把命令末尾的 `--mix-test` 换成 `--mix-jitter`，可模拟声卡每次取 1,024 帧、回调时间前后浮动 9 毫秒且时钟快约 0.1% 的情况。

要将开机音乐和第一首歌曲片段录入当前目录，请将 `--mix-test` 换成以下选项之一。录音会绕过声卡混音队列，建议与缺样测试分开运行。

| 选项 | 用途 |
|---|---|
| `--dump-061 song.wav` | 试听。以首段 DAC 的采样率保存整段音频，切换采样率时按各段实际时长转换，去掉最后一次写入后持续保持的末值。 |
| `--dump-061-raw codes.wav` | 逐点比对。保留每次锁存的原始 10 位 DAC 输出，包括末尾保持值。WAV 头使用采样点中出现的最高采样率，跨采样率的文件请用上一项试听。 |

例如，开机音乐使用 63,833 Hz，第一首歌曲使用 31,958 Hz。两段合录时，试听模式会保持歌曲的正常速度。`--press` 的行列均为 0–7，`--dump-ram` 的地址范围须在 64 KiB 内。调试用的 `--dsp-play` 接收完整的 18 字节语音帧。

R2 的 32 位和 64 位构建均通过 1,583 组等待循环状态对照。虚拟声卡抖动测试中，第一首歌曲在第 21–36 秒、华容道在第 23–30 秒均无缺样。测试使用 Windows 虚拟声卡和 SDL 模拟音频驱动，实际声卡延迟会随设备变化。

更多资料见[实现与测试记录](NOTES.md)、[061 性能分析](docs/nc3000-wqx-web-061.md)和[按键映射](key_new.cpp)。

---

## 上游硬件资料与截图

<details>
<summary>NC2000 / NC2600 hardware overview (English)</summary>

Retro device wqx nc2000/nc2600/nc1020 emulator, which emulates a 6502 SoC and peripherals. The emulator runs firmware dumped from physical device.

Cross-platform, supports running on windows/linux/mac.

nc2000/nc2600 is a series of 6502-based portable computer:
<img width="700" alt="image" src="https://github.com/wangyu-/NC2000/assets/4922024/e9d5bca8-2824-442b-9e22-b13e5e4a0eb6">
<br>
[image source](https://www.bilibili.com/video/BV1EW411C77i)

The device has following hardware:

* 5MHZ 6502 CPU, integrated inside SPDC1024 SoC    (implemented in `cpu.cpp` and `cpu.h`)
* 512K x 8 Bit Nor Flash with Bus Flash interface, named SPR4096 (`nor.cpp` `nor.h`)
* 32M x 8 Bit NAND Flash Memory, supplied by either Samsung or Toshiba (`nand.cpp` and `nand.h`)
* 24K internal ram, 32K external ram, 4k addition ram built inside SPR4096  (`ram.cpp` and `ram.h`)
* 00h~03Fh as special registers of SoC, also called IO Ports (`io_new.cpp` and `io_new.h`)
* memory mapping from 0000h~FFFFh controlled by `00h` as "bank switch", `0Ah[0:3]` as "BIOS bank switch", `0Ah[8]` as "ROM/RAM select", `0D[0:1]` as "volume select", `0D[2]` as "ramb select" (`mem.cpp` `mem.h`)
* 160*80 LCD with SPLD803A as LCD driver (`display.cpp` and `display.h`)
* SPDS104A DSP with speaker (`sound.cpp` and `sound.h` and `dsp_new/`)
* QWERT keyboard (`key_new.cpp` and `key_new.h`)
* IrDA and Serial port (UART protocol) (`iv_uart.cpp` and `iv_uart.h`)

PCB layout:

<img width="600" alt="image" src="https://github.com/user-attachments/assets/43768f20-fb8a-4ea3-a1d3-6bf1794c4a7a">
<br>
<br>

</details>

<details>
<summary>展开查看上游模拟器截图</summary>

<img width="812" alt="image" src="https://github.com/user-attachments/assets/541a872a-c93b-438b-9c44-86c8df19c784" />

<img width="405" alt="image" src="https://github.com/user-attachments/assets/8946b77e-9426-4a52-8a29-f0f7e988c189" />

<img width="405" alt="image" src="https://github.com/user-attachments/assets/13b3e1d3-822f-42a0-845d-19e1e366426f" />

<img width="405" alt="image" src="https://github.com/user-attachments/assets/a0c4e8f3-09b6-4a2f-b8f2-1998a0172351" />

<img width="405" alt="image" src="https://github.com/user-attachments/assets/4ca56d3b-24ce-427c-9646-4f319dbfbe06" />

<img width="816" alt="image" src="https://github.com/user-attachments/assets/0d281a72-f8f2-424e-b0ac-105ed01478a6" />

<br>

<img width="270" alt="image" src="https://github.com/user-attachments/assets/03c426b6-b2bc-434d-adf6-97dbe8f60144">
<img width="270" alt="image" src="https://github.com/user-attachments/assets/3ff956a8-83b9-42bf-a57d-63398c73c981">
<img width="270" alt="image" src="https://github.com/user-attachments/assets/b95e775c-2e61-40f8-bd37-905af0d6c772">


<br>
<img width="270" alt="image" src="https://github.com/wangyu-/NC2000/assets/4922024/991604a8-2b8a-442f-885a-f94f3d40b868">
<img width="270" alt="image" src="https://github.com/wangyu-/NC2000/assets/4922024/15f89720-2ba4-41b6-91f0-5041deb68c3b">
<img width="270" alt="image" src="https://github.com/wangyu-/NC2000/assets/4922024/ce8f6dea-a2ab-46ac-bdc0-6a93b821640e">

<br>

<img width="270" alt="image" src="https://github.com/wangyu-/NC2000/assets/4922024/d2d0d8b7-a291-4778-9d2c-511ce0c4017e">
<img width="270" alt="image" src="https://github.com/wangyu-/NC2000/assets/4922024/b699cf4a-4831-4203-9446-9b6f7f257caa">
<img width="270" alt="image" src="https://github.com/wangyu-/NC2000/assets/4922024/07fc2e49-46f8-4d84-8402-7bbdbd33d239">

</details>

## 上游机型与通用功能

文曲星nc2000/nc2600/nc1020模拟器。跨平台，可以运行在windows/linux/mac。

### 通用功能

* 运行从真机dump的rom
* 兼容真机软件，和各种自制内核
* 下载, 上传文件, 保存
* 发音，蜂鸣器
* 4灰度
* 液晶格栅效果, 液晶残影, 液晶屏侧面的小图标
* 热键唤醒, 闹铃唤醒
* [红外/串口通信](https://github.com/wangyu-/NC2000/wiki/%E7%BA%A2%E5%A4%96-%E4%B8%B2%E5%8F%A3%E9%80%9A%E4%BF%A1)
* [即时存档](https://github.com/wangyu-/NC2000/wiki/%E5%8D%B3%E6%97%B6%E5%AD%98%E6%A1%A3)
* 超频

经测试支持的rom:
* nc2000a `官方3.3`
* nc2000c `官方3.5`
* nc2600c `官方3.2`, `3.5内核 by 73139`,`3.5内核简体版 by luxietian` ,`4.1内核 by qiqi`, `4.1内核保留剑桥版 by qiqi`, `非常4.2内核 by 41824984`, `5.0内核 by epc`
* 哈电族nc2000 `官方3.6B`
* nc1020 `官方3.6` `4.3内核by SAILOR-HB` `4.9内核 by ZHY` `5.3内核 by 逍遥人`
* 哈电族nc1020 `官方5.2`

更多介绍见wiki [概述](https://github.com/wangyu-/NC2000/wiki/%E6%A6%82%E8%BF%B0)

## NC2000 与 NC1020 按键

NC3000 的发音键为 **Page Up**。以下是 NC2000 与 NC1020 的常用键位。

```
英汉 名片 计算 行程 测验 时间 网络 ：F5~F11
on/off ： F12

发音 报时：; '
求助 中英数 输入法 ： [ ] \
红外：Alt

跳出 ： ESC
翻页上 翻页下 ： , ?

复位：ctrl+shift+F12
```
其他的键都跟直觉相符，与电脑上的同名键对应

* `TAB`可以切换快进模式
* <code>\`</code> 可以进入模拟器内置的命令行
* SHIFT + <code>\`</code> 可以切至其它键位

具体见wiki [模拟器键位](https://github.com/wangyu-/NC2000/wiki/%E6%A8%A1%E6%8B%9F%E5%99%A8%E9%94%AE%E4%BD%8D)

## 模拟器参数

### 切换型号和 ROM

```powershell
.\nc2000.exe --nc2000 --rom roms/nc2000  # NC2000 官方 3.5
.\nc2000.exe --nc2000 --rom roms/nc2600  # NC2600 官方 3.2
.\nc2000.exe --nc1020 --rom roms/nc1020  # NC1020 官方 3.6
```
更多见wiki [切换不同机型和内核](https://github.com/wangyu-/NC2000/wiki/%E5%88%87%E6%8D%A2%E4%B8%8D%E5%90%8C%E6%9C%BA%E5%9E%8B%E5%92%8C%E5%86%85%E6%A0%B8)

### 超频

```
nc2000.exe --oc 2 （超频到2倍速）
```

### 调整屏幕

#### 调整背景颜色
```
nc2000.exe --rgb-scale 1,1,0.92
```
屏幕背景色为红1.0绿1.0蓝0.92，也就是淡黄色背景，效果：

<img width="500" alt="image" src="https://github.com/user-attachments/assets/e6bc079c-eb38-4bae-a706-3b9cd9108615" />

#### 调整屏幕尺寸
```
nc2000.exe --pixel-size 3 --gap-size 1 --lcd-scale 1
```
每个wqx像素对应3个屏幕像素，wqx像素间隔对应1个屏幕像素，缩放1倍

### 完整参数

见wiki [模拟器参数](https://github.com/wangyu-/NC2000/wiki/%E6%A8%A1%E6%8B%9F%E5%99%A8%E5%8F%82%E6%95%B0)

## 模拟器命令行

按<code>`</code>进入模拟的内置的命令行后，可以输入各种命令，如图：

<img width="500" alt="image" src="https://github.com/user-attachments/assets/ab0955ee-38ec-4757-87fb-f99eb03c6210" />

### 文件传输

`mkdir dir1`：在文曲星当前目录内创建一个名为`dir1`的目录。(早期版本写作`create_folder`)

`put A.bas B.bas` ：把电脑的`A.bas`下载到文曲星的当前目录，命名为`B.bas`

`put A.bas` 把电脑的`A.bas`下载到文曲星的当前目录，命名为`A.bas` (也就是上一个命令省略了一个参数的形式)

`get B.bas A.bas` ：把文曲星的当前目录的`B.bas`上传到电脑，命名为`A.bas`


#### Note

1. 以上命令需要文曲星在进入系统以后才可以运行。
2. 如何切换当前目录呢？ 你在文曲星上打开资源管理器，进入哪个目录，哪个目录就是你的当前目录。(命令`file_manager`或`f`可以快速打开文件管理器)
3. `put`命令是把文件原封不动下载到文曲星。文曲星常见的bin是加密的，需要先解密才能传到文曲星上用。 见wiki [bin加密解密](https://github.com/wangyu-/NC2000/wiki/bin%E5%8A%A0%E5%AF%86%E8%A7%A3%E5%AF%86)

### 保存闪存

`save_flash`:  把模拟器对nand和nor的修改保存到硬盘。  默认模拟器是不会写硬盘的。

另外还支持完整的状态保存，这样玩宠物猫等游戏退出模拟器后进度不会丢失，具体使用见wiki [即时存档](https://github.com/wangyu-/NC2000/wiki/%E5%8D%B3%E6%97%B6%E5%AD%98%E6%A1%A3)

### 其他命令

完整命令见wiki [模拟器命令](https://github.com/wangyu-/NC2000/wiki/%E6%A8%A1%E6%8B%9F%E5%99%A8%E5%91%BD%E4%BB%A4)

## 代码基于以下项目

**这个项目本质上是Sim800和Wayback800的fork：**

[Sim800](https://github.com/banxian/Sim800 ): cc800模拟器。 作者：曾半仙

[Wayback800](https://github.com/banxian/Wayback800iOS): cc800/pc1000模拟器。（同一作者的新版）

**DSP功能基于：**

Pc1000emux。 作者：Lee。

**CPU[1]， IO，中断处理参考、复用了：**

Pc1000emux，nc3000emux旧版，nc3000emux新版(没有源码) 作者：Lee。

[1] 软件默认运行wayback的handypsp cpu实现，不过也支持pc1000emux的cpu实现用做对比查错。用 `--cpu 2`可以切换至pc1000emux的cpu

**Bin解密功能基于：**

Ftplink。 作者：Lee。

**早期版本基于：**

[nc1020模拟器SDL版](https://github.com/Wang-Yue/NC1020) 作者：Wang-Yue。

nc1020模拟器C++源码（`nc1020.cpp`, `nc1020.h`），在多个项目中出现，原作者未知。

### 感谢

感谢以上项目作者。

此外，诗诺比对本项目提供了很多帮助，特此感谢。

## Wiki

更多信息见wiki: https://github.com/wangyu-/NC2000/wiki/
