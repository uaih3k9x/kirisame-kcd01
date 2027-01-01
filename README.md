# Kirisame KCD-01

一块给 CD 机用的面板。旋钮、按键、数码管和歌词屏，由一颗 CH32V305CCT6 驱动。

[3D 装配预览（HTMLPreview）](https://htmlpreview.github.io/?https://github.com/uaih3k9x/kirisame-kcd01/blob/6e81fccebd87cf1ddd92ce72172cdd80b106c68c/docs/index.html) / [PCB 工程与制板文件](hardware/) / [装配图](hardware/W1/Assembly.pdf)

**W1 首板已到，目前处于 EVT 阶段，尚未完成上电验证。先断电、不接屏，读完[首烧步骤](firmware-ch32/README.md#首次烧录)再动手。**

## 烧录

下载整个仓库，解压后在根目录运行 `shasum -a 256 -c SHA256SUMS`。Windows 可用 PowerShell 的 `Get-FileHash flash/*.bin` 与 [SHA256SUMS](SHA256SUMS) 逐项核对。无需重新编译。

| 顺序 | 文件 | 使用条件 |
| --- | --- | --- |
| 1 | [bringup.bin](flash/bringup.bin) | 首板体检。配合 [kcdcheck.py](firmware-ch32/tools/kcdcheck.py) 逐项检查 |
| 2 | [app.bin](flash/app.bin) | 同一块板通过显示供电检查后才能烧。USB 配置成功后会自动打开显示供电 |

用 WCH-LinkE 的 RV 模式，写入地址均为 `0x08000000`。J3 供电，TP1 的 V 只供测量。USB 不能直接下载固件。首烧文档中的命令以 `firmware-ch32/` 为工作目录，使用预编译固件时把 `build/` 换成 `../flash/`。Windows 运行检测脚本需要 pyserial。

可以直接让 Codex 帮忙：

> 先读 AGENTS.md 和首烧步骤，带我检查这块 KCD-01 W1。每次只说下一步，等我报测量结果。先别写入芯片。

## 开发

见[工具链与构建](firmware-ch32/README.md)、[应用协议](firmware-ch32/app/README.md)和 [W1 接线表](B2/W1/electronics/wiring.csv)。在 firmware-ch32 目录执行 `make test` 跑主机测试，`make bringup app` 编译两份固件。host 目录提供配套桥接脚本，firmware 目录仅供旧协议回归测试。

## 许可

[原创硬件设计](hardware/)采用 [CERN-OHL-P-2.0](hardware/LICENSE.txt)。预览页内嵌的 Three.js 保留原 MIT 声明。项目原创代码采用 [MIT](LICENSE)。[沁恒头文件](firmware-ch32/vendor/wch/SOURCE.md)保留原声明，仅用于沁恒芯片。内置字形遵循 [SIL OFL 1.1](firmware-ch32/app/LXGW-OFL.txt)。预编译固件供 W1 样板自用调试，USB VID/PID 沿用厂商示例，请勿直接用于产品。
