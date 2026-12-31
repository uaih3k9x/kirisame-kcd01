# KCD-01 W1 固件（CH32V305CCT6）

- `bsp/` 板级底层，接口见 [bsp.h](bsp/bsp.h)
- `bringup/` 首板体检固件，`tools/kcdcheck.py` 是配套的电脑端
- `app/` 正式固件
- `vendor/wch/` 沁恒寄存器头文件，来源与许可见其中的 SOURCE.md

引脚以 `B2/W1/electronics/wiring.csv` 为准。STM32G0、CH32V203 的旧固件不能烧到这块板。

## 构建

工具链是 xPack GNU RISC-V Embedded GCC 14.3.0-1（darwin-arm64），解压在 `.toolchain/`。

- 来源：https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/releases/tag/v14.3.0-1
- SHA-256：`1cb71ea516a0b1042b8f7b584da2d4aee97d425f6b74ad96c37e791142a4784c`
- 许可：GCC 为 GPL-3.0 附运行库例外，各组件许可见解压目录的 `distro-info/licenses`

```sh
make test       # 主机测试，不需要工具链
make bringup    # build/bringup.bin
make app        # build/app.bin
```

## 首次烧录

需要 WCH-LinkE（RV 模式）、万用表、带防呆的 USB 线束，最好有限流电源。
烧录软件用 [wlink](https://github.com/ch32-rs/wlink/releases)（第三方开源，macOS 可用），或沁恒 MounRiver Studio、Windows 上的 WCH-LinkUtility。

1. **断电检查。** 量 V33、V_AON、V5、LCD_3V3 对地，都不应短路。先不接屏。
2. **接线。** TP1 从背面看、数码管在上，左到右是 R、CK、G、IO、V。先接 G，再接 IO（SWDIO）和 CK（SWCLK），建议把 R（NRST）也接上，恢复时有用。**V 不要接 LinkE 的电源输出**，它只供测量。
3. **上电。** 由 J3 的 USB 供电，量 V33 应约 3.3 V。此时 V5 应为 0，因为显示供电默认关。
4. **先看状态，再烧。** 如果提示有读保护，先停下：wlink 会为解除保护改写选择字。

   ```sh
   wlink status
   wlink flash --address 0x08000000 build/bringup.bin
   ```

5. **看结果。** 灯依次亮一轮，之后 A 灯每秒闪一次。灯未焊时只看脚本。

   ```sh
   python3 tools/kcdcheck.py --log first-board.log
   ```

6. **打开显示供电。** 输入 `go`，按提示断电量 V5、LCD_3V3 对地。没有短路就重新插上，再运行脚本，输入 `go`，然后输入 `measured`。
7. **量电压。** V5 应为 4.6 到 5.25 V，LCD_3V3 应为 3.2 到 3.4 V，超出就立即输入 `off`。先不接屏量一遍，断电接屏后再来一遍。
8. **人眼确认。** 按提示输入 `y 编号` 或 `n 编号`。没装的器件输入 `skip 编号`；60 秒内一个键都没动过，按键步骤会自动记为“未安装，跳过”。

启动后会依次测：启动灯、晶振、V33、USB、上电前检查、显示供电、屏、数码管、按键、编码器、指示灯。每步都限时，失败会记录并继续。

每次授权只能开一次显示供电，复位后要重新授权。60 秒内没有授权就跳过，之后可以再发。装了按键时，也可以在“上电前检查”这一步长按 MODE 2 秒；长按前必须所有键都松开过，所以脚悬空或短接到地都不会触发。

**正式固件（`build/app.bin`）会在 USB 配置成功后自动打开显示供电。** 每块板都要先用体检固件通过“显示供电”这一步，才能烧正式固件。固件里没有互锁，靠人把关。

### USB 不通时

结果始终写在 RAM `0x20000000` 起的 512 字节里，用 LinkE 读：

```sh
wlink dump 0x20000000 512 -o ram.bin
python3 tools/kcdcheck.py --ram ram.bin
```

读取会短暂暂停内核。隔几秒读两次，“已运行”秒数在增长就说明固件活着；不增长先执行 `wlink resume`。

**没有 USB 也能授权。** 上面的解码结果末尾会打印一条 `wlink write-mem … && wlink reset quit` 命令，量过对地电阻后执行它，复位后固件就会打开显示供电。口令只能用一次，断电后也会换，所以要用最近一次读出的命令。

也可以看实时文本。LinkE 固件需 2.10 以上；看完要关掉，否则可能影响下一次连接。

```sh
wlink sdi-print enable      # 再打开 LinkE 自己的串口
wlink sdi-print disable
```

### 异常停机

程序进异常后会先关显示，再自动复位。累计 3 次就停机，A 灯快闪（亮灭各 0.1 秒），不再复位；看门狗已启动时，停机循环会自己喂狗。异常原因、出错地址和计数留在 RAM，用上面的读取方法查看，体检固件和正式固件都适用。

断电重插、按复位键、用 LinkE 复位或重新烧录后，计数从 0 开始；连续正常运行 10 分钟也会清零。

### 恢复

- 固件从不占用 PA13/PA14，不改选择字，不开读保护，所以正常情况下可以直接重新烧录。
- 连不上时，接好 R 后执行 `wlink --chip CH32V30X erase --method pin-rst`，再重新烧录。
- **不要用 `--method power-off`**，它靠 LinkE 给目标板供断电，与本板的供电方式冲突。
- BOOT0 在芯片内部接地，不能靠按键进 USB 下载模式。

## 需要知道的限制

- **硬件检测不到显示支路短路。** U7（TPS22918）没有故障输出，V5 和 LCD_3V3 也没接 ADC。固件只能看两个间接迹象：V33 跌到约 2.96 V，或上次打开显示供电的 0.1 秒内板子复位。出现就依次关背光、断电、把总线停在安全电平，并锁定到下次复位。没有锁定不代表显示供电正常。
- **屏和数码管只写不读。** 固件只能报“已执行”，好坏要人看。
- **晶振失效时**自动改用内部时钟，主频不变。内部时钟误差可达 ±1.6%，USB 要求 ±0.25%，所以 USB 可以试但不保证。运行中晶振停振会自动复位一次，再用内部时钟启动。
- **RAM 按 32 KiB 使用。** 芯片标称 64 KiB，但选择字可配成 32 KiB；体检固件会显示出厂配置。
- USB 的 VID/PID 借用沁恒示例，只能自用。

## 改版建议

只记录，不改动 W1 图纸。

1. V5 或 LCD_3V3 分压后接空闲的 ADC 脚（PC0 至 PC5 都空着），让固件能测到显示供电。
2. 或把 U7 换成带故障输出的限流开关。
