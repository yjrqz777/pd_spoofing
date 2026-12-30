/**
 * @file    bsp_uart.h
 * @brief   日志串口（USART1）BSP 驱动接口
 * @note    引脚与波特率见 user_config.h 的「4.8 日志串口 USART1」。
 *          发送方向采用环形缓冲区 + TXE 中断：上层写入缓冲区后立即返回，
 *          由中断逐字节发出；缓冲区满时等待中断腾出空间，不丢数据。
 */

#ifndef __BSP_UART_H__
#define __BSP_UART_H__

#ifdef __cplusplus
extern "C" {
#endif

#include "user_global.h"

/**
 * @brief  初始化日志串口（USART1，8N1，仅发送）
 * @param  baudrate 波特率
 * @note   完成 USART1/GPIO 时钟使能、LOG_TX 引脚复用推挽配置、
 *         USART 初始化、发送环形缓冲区初始化、NVIC 与中断配置。
 */
void BspUartInit(uint32_t baudrate);

/**
 * @brief  发送一个字节
 * @param  u8Data 待发送字节
 * @note   写入发送环形缓冲区后立即返回；缓冲区满时等待中断发送腾出空间。
 *         不能在中断上下文或关中断临界区内调用。
 */
void BspUartSendByte(uint8_t u8Data);

/**
 * @brief  发送一段数据
 * @param  pu8Data 待发送数据首地址
 * @param  u32Len  待发送字节数
 * @note   数据按顺序进入发送环形缓冲区，由 TXE 中断逐字节发出。
 *         缓冲区满时分批写入并等待，保证整段数据不丢失。
 *         不能在中断上下文或关中断临界区内调用。
 */
void BspUartSendBuf(const uint8_t *pu8Data, uint32_t u32Len);

#ifdef __cplusplus
}
#endif

#endif /* __BSP_UART_H__ */
