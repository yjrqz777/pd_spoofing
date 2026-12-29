/**
 * @file    log.h
 * @brief   轻量级日志库（基于 rxi/log.c 裁剪）公共接口定义
 * @note    提供 TRACE~FATAL 六级日志宏，统一经 log_log() 分发：
 *          - stdout 输出由 L.quiet 与 L.level 控制；
 *          - 可选的文件/自定义回调输出由 LOG_FILE 开关控制；
 *          - 时间戳由外部通过 log_init() 注册回调提供。
 *
 *          编译期配置宏（均可用 -D 在编译选项中覆盖）：
 *          - LOG_COLOR         : 1 = stdout 输出带 ANSI 颜色（终端需支持）
 *          - LOG_LITE          : 1 = 精简输出（仅 "[级别]: 消息"），0 = 带时间/文件/行号
 *          - LOG_FILE          : 1 = 编译回调/文件输出接口，0 = 裁掉以节省 RAM/Flash
 *          - LOG_DEFAULT_LEVEL : 默认最低输出级别（默认 LOG_INFO）
 *
 * @copyright Copyright (c) 2020 rxi (MIT License)
 */

#ifndef LOG_H
#define LOG_H

#include <stdio.h>
#include <stdarg.h>
#include <stdbool.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 日志库版本号 */
#define LOG_VERSION     "0.1.0"

#ifndef LOG_COLOR
#define LOG_COLOR       0   /**< 1：stdout 使用 ANSI 颜色；0：不着色 */
#endif
#ifndef LOG_LITE
#define LOG_LITE        1   /**< 1：精简格式（仅级别+消息）；0：输出时间/文件/行号 */
#endif
#ifndef LOG_FILE
#define LOG_FILE        0   /**< 1：使能文件/回调输出接口；0：裁掉以节省 RAM */
#endif
#ifndef LOG_DEFAULT_LEVEL
#define LOG_DEFAULT_LEVEL LOG_INFO  /**< 默认最低输出级别：低于该级别的日志不输出 */
#endif

/**
 * @brief 日志事件，传给自定义输出回调
 * @note  ap 为可变参数列表，仅在回调执行期间有效；time 字段本工程不使用，恒为 NULL
 */
typedef struct {
  va_list ap;         /**< 可变参数列表（由 log_log 通过 va_start 建立） */
  const char *fmt;    /**< printf 格式串 */
  const char *file;   /**< 调用日志宏的源文件名 */
  struct tm *time;    /**< 时间（本工程不使用，恒为 NULL） */
  void *udata;        /**< 注册回调时传入的用户数据 */
  int line;           /**< 调用日志宏的源文件行号 */
  int level;          /**< 日志级别，取值 LOG_TRACE ~ LOG_FATAL */
} log_Event;

/** @brief 日志输出回调函数类型 */
typedef void (*log_LogFn)(log_Event *ev);

/** @brief 加锁/解锁回调函数类型，lock=true 上锁，lock=false 解锁 */
typedef void (*log_LockFn)(bool lock, void *udata);

/** @brief 时间回调函数类型：返回上电毫秒计数 */
typedef int (*log_time_cb)(void);

/**
 * @brief 日志级别枚举，数值越大越严重
 */
enum { LOG_TRACE, LOG_DEBUG, LOG_INFO, LOG_WARN, LOG_ERROR, LOG_FATAL };

/* 日志宏：自动附带当前文件名与行号 */
#define log_trace(...) log_log(LOG_TRACE, __FILE__, __LINE__, __VA_ARGS__)
#define log_debug(...) log_log(LOG_DEBUG, __FILE__, __LINE__, __VA_ARGS__)
#define log_info(...)  log_log(LOG_INFO,  __FILE__, __LINE__, __VA_ARGS__)
#define log_warn(...)  log_log(LOG_WARN,  __FILE__, __LINE__, __VA_ARGS__)
#define log_error(...) log_log(LOG_ERROR, __FILE__, __LINE__, __VA_ARGS__)
#define log_fatal(...) log_log(LOG_FATAL, __FILE__, __LINE__, __VA_ARGS__)
/* 原始数据输出宏：不加日志级别前缀、不追加换行 */
#define log_raw(...)   log_raw_write(__VA_ARGS__)

/**
 * @brief  获取日志级别对应的字符串名称
 * @param  level 日志级别 LOG_TRACE ~ LOG_FATAL
 * @return 级别字符串；level 非法时返回 "?"，不会越界访问
 */
const char* log_level_string(int level);

/**
 * @brief 设置加锁/解锁回调（用于多任务或中断与主循环并发输出保护）
 * @param fn    锁回调函数，传 NULL 取消加锁
 * @param udata 传给锁回调的用户数据
 */
void log_set_lock(log_LockFn fn, void *udata);

/**
 * @brief 设置最低输出级别
 * @param level 低于该级别的日志不再输出（LOG_TRACE ~ LOG_FATAL）
 */
void log_set_level(int level);

/**
 * @brief 设置静默模式（只关闭 stdout 输出，不影响已注册的回调）
 * @param enable true：关闭 stdout 输出；false：恢复输出
 */
void log_set_quiet(bool enable);

/**
 * @brief  日志模块初始化：一次设置时间戳回调与最低输出级别
 * @param  cb    时间回调函数（返回上电毫秒数）；传 NULL 表示不启用时间戳（恒为 0）
 * @param  level 最低输出级别 LOG_TRACE ~ LOG_FATAL；超出范围时保持原级别不变
 * @note   建议在系统初始化阶段调用一次。
 */
void log_init(log_time_cb cb, int level);

/**
 * @brief  获取当前时间戳（毫秒）
 * @return 已注册回调的返回值；未注册回调时返回 0
 */
int log_time(void);

#if LOG_FILE == 1
/**
 * @brief  注册自定义输出回调
 * @param  fn    回调函数
 * @param  udata 传给回调的用户数据（出现在 log_Event.udata）
 * @param  level 该回调接收的最低日志级别
 * @return 0 成功；-1 回调表已满
 */
int log_add_callback(log_LogFn fn, void *udata, int level);

/**
 * @brief  将日志输出到指定文件流
 * @param  fp    目标文件流（需保持打开状态）
 * @param  level 写入该文件的最低日志级别
 * @return 0 成功；-1 回调表已满
 */
int log_add_fp(FILE *fp, int level);
#endif

/**
 * @brief  输出一条日志（由 log_xxx 宏调用，一般不直接调用）
 * @param  level 日志级别
 * @param  file  源文件名（宏自动传入 __FILE__）
 * @param  line  源文件行号（宏自动传入 __LINE__）
 * @param  fmt   printf 格式串
 * @param  ...   格式串参数
 */
void log_log(int level, const char *file, int line, const char *fmt, ...);

/**
 * @brief  输出原始数据（不带日志级别前缀、不追加换行、不受级别/quiet 过滤）
 * @param  fmt printf 格式串
 * @param  ... 格式串参数
 * @note   直接经 stdout 输出，仅受加锁保护；格式（含换行符）完全由调用者控制。
 *         适用于打印数据帧、表格、二进制转储等需要原样输出的场景。
 *         底层实现函数；业务代码请使用 log_raw(...) 宏。
 */
void log_raw_write(const char *fmt, ...);

#ifdef __cplusplus
}
#endif

#endif /* LOG_H */
