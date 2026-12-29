/**
 * @file    log.c
 * @brief   轻量级日志库实现（基于 rxi/log.c 裁剪）
 * @note    - 输出格式由 LOG_LITE / LOG_COLOR 决定；
 *          - 时间戳来源于外部通过 log_init() 注册的回调；
 *          - LOG_FILE == 0 时回调表整体裁掉，不占用 RAM。
 * @copyright Copyright (c) 2020 rxi (MIT License)
 */

#include "log.h"

#if LOG_FILE == 1
/** @brief 最多可注册的输出回调数量 */
#define MAX_CALLBACKS 32

/**
 * @brief 输出回调注册表项
 */
typedef struct {
  log_LogFn fn;   /**< 回调函数，NULL 表示空槽位 */
  void *udata;    /**< 传给回调的用户数据 */
  int level;      /**< 该回调接收的最低日志级别 */
} Callback;
#endif

/**
 * @brief 日志库全局状态（零初始化，级别取默认值）
 */
static struct {
  void *udata;       /**< 锁回调的用户数据 */
  log_LockFn lock;   /**< 锁回调，NULL 表示不加锁 */
  int level;         /**< 最低输出级别 */
  bool quiet;        /**< true：关闭 stdout 输出 */
#if LOG_FILE == 1
  Callback callbacks[MAX_CALLBACKS];  /**< 回调表，从下标 0 起连续填充 */
#endif
} L = {
  .level = LOG_DEFAULT_LEVEL,
};

/** @brief 外部通过 log_init() 注册的时间回调，NULL 时时间戳恒为 0 */
static log_time_cb s_pfTimeCb;

#if LOG_LITE == 1
/** @brief 精简模式的级别字符表：T/D/I/W/E/F */
static const char *level_strings[] = {
  "T", "D", "I", "W", "E", "F"
};
#else
/** @brief 完整模式的级别名称表 */
static const char *level_strings[] = {
  "TRACE", "DEBUG", "INFO", "WARN", "ERROR", "FATAL"
};
#endif

#if LOG_COLOR == 1
/** @brief 各日志级别对应的 ANSI 颜色转义序列 */
static const char *level_colors[] = {
  "\x1b[94m", "\x1b[36m", "\x1b[32m", "\x1b[33m", "\x1b[31m", "\x1b[35m"
};
#endif

/**
 * @brief  获取当前时间戳（毫秒）
 * @return 已注册回调的返回值；未注册回调时返回 0
 */
int log_time(void)
{
  if (s_pfTimeCb == NULL) {
    return 0;
  }
  return s_pfTimeCb();
}

/**
 * @brief  stdout 输出回调（向 printf 重定向的串口输出日志）
 * @param  ev 日志事件
 * @note   LOG_LITE == 1 时仅输出 "[级别]: 消息"；
 *         否则输出 "毫秒 级别 文件:行号: 消息"。
 */
static void stdout_callback(log_Event *ev) {
  /* 时间戳：上电毫秒计数（不依赖 RTC / newlib time()） */

#if LOG_LITE == 1
  printf("[%-2s]: ", log_level_string(ev->level));
#else
  unsigned uptime_ms = (unsigned)(log_time());
  #if LOG_COLOR == 1
    printf(
      "%ums %s%-5s\x1b[0m \x1b[90m%s:%d:\x1b[0m ",
      uptime_ms, level_colors[ev->level], log_level_string(ev->level),
      ev->file, ev->line);
  #else
    printf(
      "%ums %-5s %s:%d: ",
      uptime_ms, log_level_string(ev->level), ev->file, ev->line);
  #endif
#endif

  vprintf(ev->fmt, ev->ap);
  printf("\r\n");
  fflush(stdout);
}

/**
 * @brief 上锁：已注册锁回调时调用之
 */
static void lock(void)   {
  if (L.lock) { L.lock(true, L.udata); }
}

/**
 * @brief 解锁：已注册锁回调时调用之
 */
static void unlock(void) {
  if (L.lock) { L.lock(false, L.udata); }
}

/**
 * @brief  获取日志级别对应的字符串名称
 * @param  level 日志级别 LOG_TRACE ~ LOG_FATAL
 * @return 级别字符串；level 非法时返回 "?"
 */
const char* log_level_string(int level) {
  if (level < LOG_TRACE || level > LOG_FATAL) {
    return "?";
  }
  return level_strings[level];
}

/**
 * @brief 设置加锁/解锁回调
 * @param fn    锁回调函数，传 NULL 取消加锁
 * @param udata 传给锁回调的用户数据
 */
void log_set_lock(log_LockFn fn, void *udata) {
  L.lock = fn;
  L.udata = udata;
}

/**
 * @brief 设置最低输出级别
 * @param level 低于该级别的日志不再输出
 */
void log_set_level(int level) {
  L.level = level;
}

/**
 * @brief 设置静默模式（只关闭 stdout 输出，不影响回调）
 * @param enable true：静默；false：恢复输出
 */
void log_set_quiet(bool enable) {
  L.quiet = enable;
}

#if LOG_FILE == 1

/**
 * @brief  文件输出回调（向 log_add_fp 指定的 FILE* 写日志）
 * @param  ev 日志事件，ev->udata 为目标 FILE*
 * @note   格式规则与 stdout_callback 相同。
 */
static void file_callback(log_Event *ev) {
  FILE *fp = (FILE *)ev->udata;

#if LOG_LITE == 1
  fprintf(fp, "[%-2s]: ", log_level_string(ev->level));
#else
  unsigned uptime_ms = (unsigned)(log_time());
  #if LOG_COLOR == 1
    fprintf(fp,
      "%ums %s%-5s\x1b[0m \x1b[90m%s:%d:\x1b[0m ",
      uptime_ms, level_colors[ev->level], log_level_string(ev->level),
      ev->file, ev->line);
  #else
    fprintf(fp,
      "%ums %-5s %s:%d: ",
      uptime_ms, log_level_string(ev->level), ev->file, ev->line);
  #endif
#endif

  vfprintf(fp, ev->fmt, ev->ap);
  fprintf(fp, "\r\n");
  fflush(fp);
}

/**
 * @brief  注册自定义输出回调
 * @param  fn    回调函数
 * @param  udata 传给回调的用户数据
 * @param  level 该回调接收的最低日志级别
 * @return 0 成功；-1 回调表已满
 */
int log_add_callback(log_LogFn fn, void *udata, int level) {
  for (int i = 0; i < MAX_CALLBACKS; i++) {
    if (!L.callbacks[i].fn) {
      L.callbacks[i] = (Callback) { fn, udata, level };
      return 0;
    }
  }
  return -1;
}

/**
 * @brief  将日志输出到指定文件流
 * @param  fp    目标文件流（需保持打开状态）
 * @param  level 写入该文件的最低日志级别
 * @return 0 成功；-1 回调表已满
 */
int log_add_fp(FILE *fp, int level) {
  return log_add_callback(file_callback, fp, level);
}
#endif /* LOG_FILE */

/**
 * @brief 初始化日志事件中的公共字段
 * @param ev    待初始化的日志事件
 * @param udata 传给输出回调的用户数据
 * @note  时间戳统一走 log_init() 注册的回调，不再调用 newlib 的
 *        time()/localtime()，故 log_Event.time 保留定义但恒为 NULL
 *        （log_log 中聚合初始化已清零）。
 */
static void init_event(log_Event *ev, void *udata) {
  ev->udata = udata;
}

/**
 * @brief  输出一条日志（由 log_xxx 宏调用）
 * @param  level 日志级别
 * @param  file  源文件名
 * @param  line  源文件行号
 * @param  fmt   printf 格式串
 * @param  ...   格式串参数
 * @note   全过程持有锁；stdout 输出受 quiet 与 level 过滤，
 *         已注册的回调各自按 level 过滤。
 */
void log_log(int level, const char *file, int line, const char *fmt, ...) {
  log_Event ev = {
    .fmt   = fmt,
    .file  = file,
    .line  = line,
    .level = level,
  };

  lock();

  if (!L.quiet && level >= L.level) {
    init_event(&ev, stdout);
    va_start(ev.ap, fmt);
    stdout_callback(&ev);
    va_end(ev.ap);
  }

#if LOG_FILE == 1
  for (int i = 0; i < MAX_CALLBACKS && L.callbacks[i].fn; i++) {
    Callback *cb = &L.callbacks[i];
    if (level >= cb->level) {
      init_event(&ev, cb->udata);
      va_start(ev.ap, fmt);
      cb->fn(&ev);
      va_end(ev.ap);
    }
  }
#endif

  unlock();
}

/**
 * @brief  输出原始数据（不带日志级别前缀、不追加换行、不受级别/quiet 过滤）
 * @param  fmt printf 格式串
 * @param  ... 格式串参数
 * @note   直接经 stdout 输出，仅受加锁保护；格式（含换行符）完全由调用者控制。
 *         适用于打印数据帧、表格、二进制转储等需要原样输出的场景。
 *         底层实现函数；业务代码请使用 log_raw(...) 宏。
 */
void log_raw_write(const char *fmt, ...)
{
  va_list ap;

  lock();
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
  fflush(stdout);
  unlock();
}

/**
 * @brief  日志模块初始化：一次设置时间戳回调与最低输出级别
 * @param  cb    时间回调函数（返回上电毫秒数）；传 NULL 表示不启用时间戳（恒为 0）
 * @param  level 最低输出级别 LOG_TRACE ~ LOG_FATAL；超出范围时保持原级别不变
 * @note   建议在系统初始化阶段调用一次。
 */
void log_init(log_time_cb cb, int level)
{
  s_pfTimeCb = cb;
  if (level >= LOG_TRACE && level <= LOG_FATAL) {
    L.level = level;
  }
}
