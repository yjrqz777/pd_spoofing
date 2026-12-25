# 变更日志（restructure 分支）

记录 `restructure` 分支的缺陷修复与构建验证结果。

---

## 2026-12-25：固件缺陷修复与零告警编译清理

本次按模块拆分为 7 个独立提交，全部通过 MounRiver Studio 2（`riscv-none-embed-gcc`，`-Os`）全量重编验证，**0 error / 0 warning**（`text=48256, data=552, bss=4992`）。

| 提交 | 模块 | 变更内容 |
|---|---|---|
| `1c97545` | `Code/UserBsp/bsp_gpio.c` | 补齐 `BspGpioReadVoutFg()` 缺失的 `return` 语句，修复返回值未定义问题。 |
| `5a60b58` | `Code/UserDev/st7789v/dev_st7789v.c` | 修复 `DevSt7789vDrawLine` / `DevSt7789vDrawRectangle` / `DevSt7789vDrawCircle` 上方因嵌套注释 `/* */ */` 导致的编译错误。 |
| `ea752d1` | `Code/UserDev/sensor/dev_sensor.c` | 1. 将 VBUS / VOUT / IBUS 三个 `tFilterEma` 滤波器移至模块级 `static`，在 `DevSensorTask()` 首次运行时初始化一次，修复每次采样重置滤波器导致 EMA 失效的问题。<br>2. 修正 `DevSensorConvertVbus()` 与 `DevSensorConvertVout()` 中互换的换算系数宏（`BOARD_VBUS_CODE_TO_V` / `BOARD_VOUT_CODE_TO_V`）。<br>3. 修正内部函数拼写 `DevSensorDrocess` → `DevSensorProcess`。 |
| `52e3d0b` | `Code/UserDev/pd/dev_pd.h`<br>`Code/UserDev/pd/dev_pd.c` | 1. **错误恢复与 Wait 重试**：`Reject` / `Wait` 在已有契约时回退到 `READY`、无契约时进入 `ERROR`，且 `ERROR` 状态下档位表仍在时允许重新发起请求；收到 `Wait` 后按 `tSinkRequest`（100ms）退避重试最多 `DEV_PD_REQ_TRY` 次。<br>2. **超时自恢复**：区分 `DEV_PD_T_ACCEPT`（500ms）与 `DEV_PD_T_PS_RDY`（600ms，大于协议 `tPSTransition` 550ms），超时后发送 Soft Reset 重新同步，不再永久卡死在 `ERROR`。<br>3. **防止中途换档丢失**：`u8PendIndex` 改为在发出 Request 后清零，不再在收到 `PS_RDY` 时误清协商途中新登记的档位。<br>4. **安全查表与防退档**：新增 `PdFindPdo()` 按报文序号查找 PDO，替换直接下标 `tPdo[u8ReqIndex - 1]`；收到源端重发能力报文时优先沿用上次请求的档位而非回退到 5V；透传 `BspPdSend()` 的 `E_BUSY` 避免计入发送失败。<br>5. 断连时清空档位表与待发状态，重连时消息 ID 归零。 |
| `74d8dbf` | `Code/UserApp/user_pd.h`<br>`Code/UserApp/user_pd.c` | 1. **输出安全门控**：`UserPdApply()` 改为同时检查 `tTgt.u8WantOutput`、CC 已连接、`E_DEV_PD_READY` 以及生效 PDO 与目标 PDO 一致，协商未就绪或断连时强制关断 VOUT。<br>2. 断连时自动清除 `tTgt.u8WantOutput`（重连后需重新长按确认输出）；新充电器档位数变少时自动回退到默认档位；已在目标档位时跳过重复 Request。<br>3. 补齐 `user_pd.h` 中已声明但未实现的 `UserPdIsReady()`，并移除已废弃的 `USER_PD_AUTOSTART_MS` 宏。 |
| `f0ae338` | `Code/UserBsp/bsp_pdsink.h`<br>`Code/UserBsp/bsp_pdsink.c` | 1. 新增开关 `BSP_PD_TX_WAIT_GOODCRC`（默认 1），恢复 `BspPdSend()` 的 GoodCRC 等待与重发机制：接收窗口扩至约 1.2ms（覆盖 `tReceive` 0.9–1.1ms），校验 SOP0、帧长、消息类型及 MessageID，收到非匹配帧时重启接收；`IF_TX_END` 超时时直接恢复接收并重发。<br>2. 补齐 `#include "bsp_time.h"`，消除 `BspTime2Start` / `BspTime2Close` 隐式声明告警。<br>3. 在 `USBPD_IRQHandler` 启动 TIM2 前提前置 `tFlag.u8AckPend = 1`，并在 `TIM2_UP_IRQHandler` 入口及 `BspPdPhyReset()` 中关闭 TIM2，消除 30us 应答窗口竞态。 |
| `f628c80` | `Code/UserApp/user_display.c` | 1. 补齐 `#include "UserBsp/bsp_gpio.h"`，消除 `BspGpioSetLed` / `BspGpioReadVoutFg` 隐式声明告警。<br>2. 移除未使用的 `DisplayLightUpOneByOne()`，消除 `-Wunused-function` 告警。<br>3. `UserDisplayTask()` 查表调用前增加 `tSysData.eState < E_SYSTEM_MAX` 越界保护。 |

### 后续实机验证建议

- **GoodCRC 兼容性**：若遇到个别非标充电器响应异常，可将 `Code/UserBsp/bsp_pdsink.h` 中 `BSP_PD_TX_WAIT_GOODCRC` 临时改为 `0u` 对比日志。
- **VOUT 开关行为**：验证在未协商完成或拔插线时 VOUT 保持断开，协商 `READY` 且长按 KEY3 后导通，换档期间按预期断开并重新确认。
