# 变更日志（restructure 分支）

记录 `restructure` 分支的缺陷修复、回退记录与构建验证结果。

---

## 2026-12-25：确认安全的缺陷修复（PD 协议部分已回退保持原样）

经评估，为避免未经实机验证的 PD 时序改动影响充电器兼容性，本次仅保留 **4 项确认安全的非 PD 修复**，此前对 PD 协议栈（`bsp_pdsink` / `dev_pd` / `user_pd`）的 3 个提交已全部通过 `git revert` 回退至 `56dfc98` 原状。

使用 MounRiver Studio 2（`riscv-none-embed-gcc`，`-Os`）全量清理重编通过：`text=47400, data=552, bss=4988`（仅保留原 `bsp_pdsink.c` 中 `BspTime2Start` / `BspTime2Close` 的 2 条既有告警）。

### 已保留的修复

| 提交 | 模块 | 变更内容 |
|---|---|---|
| `1c97545` | `Code/UserBsp/bsp_gpio.c` | 补齐 `BspGpioReadVoutFg()` 缺失的 `return` 语句，修复返回值未定义问题。 |
| `5a60b58` | `Code/UserDev/st7789v/dev_st7789v.c` | 修复 `DevSt7789vDrawLine` / `DevSt7789vDrawRectangle` / `DevSt7789vDrawCircle` 上方因嵌套注释 `/* */ */` 导致的编译错误。 |
| `ea752d1` | `Code/UserDev/sensor/dev_sensor.c` | 1. 将 VBUS / VOUT / IBUS 三个 `tFilterEma` 滤波器移至模块级 `static`，在 `DevSensorTask()` 首次运行时初始化一次，修复每次采样重置滤波器导致 EMA 失效的问题。<br>2. 修正 `DevSensorConvertVbus()` 与 `DevSensorConvertVout()` 中互换的换算系数宏（`BOARD_VBUS_CODE_TO_V` / `BOARD_VOUT_CODE_TO_V`）。<br>3. 修正内部函数拼写 `DevSensorDrocess` → `DevSensorProcess`。 |
| `f628c80` | `Code/UserApp/user_display.c` | 1. 补齐 `#include "UserBsp/bsp_gpio.h"`，消除 `BspGpioSetLed` / `BspGpioReadVoutFg` 隐式声明告警。<br>2. 移除未使用的 `DisplayLightUpOneByOne()`，消除 `-Wunused-function` 告警。<br>3. `UserDisplayTask()` 查表调用前增加 `tSysData.eState < E_SYSTEM_MAX` 越界保护。 |

### 已回退的 PD 提交（代码恢复至 `56dfc98` 原状）

| 回退提交 | 原提交 | 涉及模块 | 说明 |
|---|---|---|---|
| `388ea45` | `f0ae338` | `Code/UserBsp/bsp_pdsink.h`<br>`Code/UserBsp/bsp_pdsink.c` | 回退 GoodCRC 轮询等待与 TIM2 改动，避免实机充电器时序风险。 |
| `f31a2a5` | `74d8dbf` | `Code/UserApp/user_pd.h`<br>`Code/UserApp/user_pd.c` | 回退 PD 应用层输出门控与状态逻辑改动，保持 PD 部分不变。 |
| `b2a074f` | `52e3d0b` | `Code/UserDev/pd/dev_pd.h`<br>`Code/UserDev/pd/dev_pd.c` | 回退 PD 协议状态机改动，避免未实测变更影响握手流程。 |
