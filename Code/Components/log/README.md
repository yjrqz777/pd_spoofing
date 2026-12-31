# log — 轻量级日志库

基于 [rxi/log.c](https://github.com/rxi/log) 裁剪改造的 C99 日志库，属于 **Components** 层：
只依赖标准库（`stdio` / `stdarg` / `stdbool` / `time`），不依赖任何 BSP、Device、Application 代码。

| 文件 | 内容 |
|---|---|
| [src/log.h](src/log.h) | 类型、配置宏、日志宏与全部接口声明（带 Doxygen 注释） |
| [src/log.c](src/log.c) | 实现，默认经 `printf` 输出到 stdout（由工程的 `_write` 重定向到日志串口） |

---

## 1. 特点

- 6 个级别：`LOG_TRACE < LOG_DEBUG < LOG_INFO < LOG_WARN < LOG_ERROR < LOG_FATAL`，数值越大越严重
- 输出级别可在编译期（`LOG_DEFAULT_LEVEL`）和运行期（`log_init` / `log_set_level`）设置
- 支持两种输出格式：完整格式 / 精简格式（`LOG_LITE`），可选 ANSI 颜色（`LOG_COLOR`）
- 可选的文件/回调输出（`LOG_FILE`），关闭时相关代码与 384 字节回调表一起裁掉，不占 RAM
- 原始数据输出宏 `log_raw(...)`：不加级别前缀、不追加换行
- 时间戳通过回调注入（`log_time_cb`），不依赖 RTC / newlib `time()`
- 无动态内存

## 2. 配置宏（`log.h`，均可用 `-D` 在编译选项中覆盖）

| 宏 | 默认 | 说明 |
|---|---|---|
| `LOG_LITE` | `1` | `1`：精简格式，仅输出 `[级别]: 消息`；`0`：输出 `毫秒 级别 文件:行号: 消息` |
| `LOG_COLOR` | `0` | `1`：stdout 输出带 ANSI 颜色（仅 `LOG_LITE=0` 时有效，终端需支持）；`0`：不着色 |
| `LOG_FILE` | `0` | `1`：编译 `log_add_fp` / `log_add_callback` 与文件输出回调；`0`：裁掉，节省 RAM/Flash |
| `LOG_DEFAULT_LEVEL` | `LOG_INFO` | 默认最低输出级别：低于该级别的日志不输出 |

## 3. 最小用法

```c
#include "Components/log/src/log.h"     /* user_global.h 已统一包含 */
#include "UserBsp/bsp_uart.h"

int main(void)
{
    BspUartInit(115200);                /* printf 重定向到日志串口，需先于第一条日志 */

    log_init(NULL, LOG_DEBUG);          /* 设置时间回调 + 最低输出级别；时间回调暂不启用传 NULL */

    log_debug("Init begin");
    log_info("VBUS=%u mV", 5000u);
    log_warn("VBUS %u mV 低于门限", 4500u);
    log_error("PD 协商超时, state=%d", 3);
    log_raw("raw: %02X %02X\r\n", 0xAAu, 0xBBu);
}
```

## 4. 输出格式

**精简格式（`LOG_LITE == 1`，默认）：**

```
[I ]: VBUS=5000 mV
[W ]: VBUS 4500 mV 低于门限
```

级别字符：`T`/`D`/`I`/`W`/`E`/`F`，`%-2s` 对齐，行尾固定 `\r\n`。

**完整格式（`LOG_LITE == 0`，`LOG_COLOR == 0`）：**

```
12345ms INFO  src/main.c:42: VBUS=5000 mV
```

> 毫秒数来自 `log_init()` 注册的时间回调；未注册回调时恒为 `0`。
> `LOG_LITE == 1` 时不输出时间和文件/行号。

**原始数据（`log_raw`）：**

```
raw: AA BB
```

无级别前缀、无自动换行、不受级别和 `quiet` 过滤，格式完全由调用者控制。

## 5. 日志宏

```c
log_trace(fmt, ...);    log_debug(fmt, ...);    log_info(fmt, ...);
log_warn(fmt, ...);     log_error(fmt, ...);    log_fatal(fmt, ...);
log_raw(fmt, ...);      /* 原始数据，无级别前缀 */
```

`log_xxx` 宏自动附带 `__FILE__` / `__LINE__` 与级别，最终调用 `log_log()`。
`log_raw(...)` 展开为 `log_raw_write(...)`，直接 `vprintf` 到 stdout，仅受加锁保护。

## 6. 接口速查

| 接口 | 说明 |
|---|---|
| `void log_init(log_time_cb cb, int level)` | 初始化：一次设置时间回调和最低输出级别。`cb` 传 `NULL` 表示不启用时间戳；`level` 越界时保持原级别 |
| `void log_set_level(int level)` | 单独设置最低输出级别 |
| `void log_set_quiet(bool enable)` | 静默模式：关闭 stdout 输出，不影响回调 |
| `void log_set_lock(log_LockFn fn, void *udata)` | 设置加锁/解锁回调，`fn` 传 `NULL` 取消 |
| `const char* log_level_string(int level)` | 级别字符串；非法 level 返回 `"?"` |
| `int log_time(void)` | 取当前时间戳（毫秒），未注册回调返回 0 |
| `void log_raw_write(const char *fmt, ...)` | `log_raw` 宏的底层实现，一般不直接调用 |
| `void log_log(int level, const char *file, int line, const char *fmt, ...)` | 各日志宏的底层实现，一般不直接调用 |
| `int log_add_fp(FILE *fp, int level)` | 仅 `LOG_FILE == 1`：日志写入文件流，返回 0 成功 / -1 回调表满 |
| `int log_add_callback(log_LogFn fn, void *udata, int level)` | 仅 `LOG_FILE == 1`：注册自定义输出回调，返回 0 成功 / -1 回调表满 |

## 7. 回调与事件（`LOG_FILE == 1`）

- 最多注册 `MAX_CALLBACKS`（32）个回调，每个回调有自己的最低级别 `level`。
- 回调收到 `log_Event *ev`：

| 字段 | 说明 |
|---|---|
| `ev->ap` | `va_list`，**仅在回调执行期间有效**，由 `log_log` 负责 `va_start`/`va_end` |
| `ev->fmt` | printf 格式串 |
| `ev->file` / `ev->line` | 调用日志宏的源文件名 / 行号 |
| `ev->level` | 日志级别 |
| `ev->udata` | 注册时传入的用户数据 |
| `ev->time` | 本工程不使用，恒为 `NULL` |

- 文件输出格式与 stdout 相同；`log_add_fp` 内部注册的是 `file_callback`。

## 8. 接入约定

1. **输出链路**：`log_xxx` → `printf`/`vprintf` → newlib `_write` → BSP 串口（`bsp_uart.c`）。
   本库只管格式化与级别过滤，不直接操作任何串口寄存器。
2. **时间回调**：签名 `typedef int (*log_time_cb)(void);`，返回上电毫秒数。
   若 BSP 的取毫秒函数（如 `BspTimeGetMs`）返回 `uint32_t`，需先套一层返回 `int` 的包装再注册。
3. **中断上下文**：`printf` 不可重入且会阻塞等串口，**中断内禁止调用任何 `log_xxx` / `log_raw`**。
4. **并发**：协作式任务调度下主循环内的日志调用天然串行；若确有中断或其它上下文并发输出，
   通过 `log_set_lock()` 注入临界区（建议只包住串口/缓冲写入，不要长时间关中断）。
5. **标签页/终端编码**：默认 `LOG_LITE=1` 输出纯 ASCII，可在任意串口终端正常显示。

## 9. 常见问题

- **一条日志都没有**：检查 `log_init()` 的 `level` 是否高于当前打印级别（默认 `LOG_INFO`），
  以及 `LOG_LITE`/`LOG_FILE` 是否被编译选项覆盖、串口初始化是否在第一条日志之前。
- **时间戳全是 0**：未调用 `log_init()` 注册时间回调，或回调返回恒 0。
- **编译报 `log_raw_write` 未定义**：`log.c` 未加入工程编译。
- **改了 `-DLOG_FILE=1` 后 RAM 变大**：回调表 `L.callbacks` 固定占 32 × 12 = 384 字节，符合预期。

## 10. 许可证

Copyright (c) 2020 rxi，MIT License。详见 `log.c` / `log.h` 头部版权声明。
