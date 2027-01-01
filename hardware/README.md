# KCD-01 W1 硬件

140 × 36 × 1.6 mm 双层面板，主控 CH32V305CCT6。首板已到，处于 EVT 阶段，尚未完成上电验证。请勿将旧版 STM32 生产资料与 W1 混用。

| 用途 | 文件 |
| --- | --- |
| 编辑 PCB | [嘉立创 EDA 专业版工程](W1/KCD-01-W1.epro2)，导出版本 4.1.128，无同步原理图 |
| 审核制板文件 | [Gerber 与钻孔](W1/Gerber.zip) |
| 备料与接线 | [BOM](W1/BOM.csv) / [网表](W1/Wiring.csv) |
| 装配 | [位号与方向](W1/Assembly.pdf) / [背面图](W1/Back.pdf) |
| 结构试配 | [STEP](W1/KCD-01-W1.step) / [交互预览](https://htmlpreview.github.io/?https://github.com/uaih3k9x/kirisame-kcd01/blob/6e81fccebd87cf1ddd92ce72172cdd80b106c68c/docs/index.html) |

下载仓库可用支持 WebGL 2 的浏览器直接打开 `docs/index.html`。切换焊接面、拖动分解滑块，或按位号定位器件。屏、PB06、J2 等均为近似模型，装配前请核对实物尺寸和排线方向。

[首次烧录](../firmware-ch32/README.md#首次烧录)前保持断电、不接屏，先测各电源对地阻值。TP1 的 V 仅供测量。空载和接屏实测均通过后再刷正式固件。

## 硬件许可

Copyright (c) 2026–2027 Kirisame KCD-01 contributors

本目录的原创硬件设计及装配资料采用 [CERN-OHL-P-2.0](LICENSE.txt)。公开版已替换工程客户端标识，PCB 几何与连接保持原样。第三方名称、商标与库资料归原权利人所有。此前已按 MIT 发布的接线表仍可按 MIT 使用。

SPDX-License-Identifier: CERN-OHL-P-2.0
