# pd-spoofing

CH32X035G8U6 的 USB-PD 受电板固件：向电源要一档电压，按需从 XT30 输出，LCD 显示采样值。

[pd-spoofing 立创开源地址](https://oshwhub.com/yjrqz/project_jpxfyuxn)
## 硬件

- MCU：CH32X035G8U6（QFN-28，RISC-V，48MHz HSI）
- 输入：USB-C，CC1/CC2 接芯片内置 USBPD 外设
- 输出：PB12（VOUT-EN）驱动背靠背 P-MOS，XT30 端子
- 采样：VBUS/VOUT 电阻分压，IBUS 经 INA180A2 + 10mΩ 采样电阻
- 显示：ST7789V 240x135（SPI1 + DMA1 通道 3），4 颗 WS2812（TIM1 CH1 + DMA）
- 日志：USART1，115200，PB10/PB11

原理图资料见 [`doc/schematic/`](doc/schematic/)。

![pd-spoofing](doc/img/image_0.png)

## 按键

- KEY1 单击：目标档位减一
- KEY2 单击：目标档位加一
- KEY3 单击：关机页与运行页互切
- KEY3 长按约 3 秒：在运行页导通输出

上电先停在开机页约 1 秒，再进关机页（显示 INIT OK、PPS 支持情况、目标电压）。

## 代码结构

依赖只向下：Application → Device → BSP → WCH 外设库，Components 横切。

- `Code/UserApp/`：业务规则、页面、按键回调
- `Code/UserDev/`：PD 协议、按键、ST7789V、WS2812、采样、片内 Flash
- `Code/UserBsp/`：引脚、外设、中断
- `Code/Components/`：日志、环形缓冲、字体、颜色、滤波、断言
- `User/`：main 与芯片配置，`Ld/`：链接脚本

任务用 Protothread 协程调度，1ms 节拍，见 [`Code/Task.h`](Code/Task.h)。

## 编译

用 MounRiver Studio 2 打开工程，Build。工具链 `riscv-none-embed-gcc`，`-Os`。
产物在 `obj/`：`pd_spoofing.hex`、`pd_spoofing.elf`。

## 文档

- [`doc/PROJECT_LAYERING.md`](doc/PROJECT_LAYERING.md)：分层约定
- [`doc/FLOW.md`](doc/FLOW.md)：屏幕刷新流程
- [`doc/PD_RESET_ROOT_CAUSE.md`](doc/PD_RESET_ROOT_CAUSE.md)：PD 反复复位排查
- [`doc/CHANGELOG.md`](doc/CHANGELOG.md)：变更日志
