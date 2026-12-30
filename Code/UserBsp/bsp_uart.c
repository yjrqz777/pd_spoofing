/**
 * @file    bsp_uart.c
 * @brief   日志串口（USART1）BSP 驱动实现
 * @note    由 vendor 的 Debug/debug.c 中 UART 相关部分移植而来：
 *          - USART_Printf_Init()  → BspUartInit()
 *          - _write() 中的发送循环 → BspUartSendBuf()
 *          发送路径：printf/_write 是生产者，把数据写入 ringbuf；
 *          USART1 TXE 中断是消费者，逐字节取出写入 DATAR。
 *          Delay_* / _sbrk / SDI 调试通道不在此模块，仍留在 Debug/ 目录。
 */

#include "bsp_uart.h"
#include "Components/ringbuf/ringbuf.h"

/* 发送缓冲区长度，必须是 2 的幂（RingBufInit 会校验） */
#define BSP_UART_TX_BUF_SIZE    (256u)

static tRingBuf s_tRingTx;                          /**< 发送环形缓冲区实例 */
static uint8_t  s_au8BufTx[BSP_UART_TX_BUF_SIZE];   /**< 发送环形缓冲区存储区 */
static uint8_t  s_u8Ready = 0u;                     /**< 1 = 缓冲区已初始化 */

/* ========================================================================== *
 *  初始化
 * ========================================================================== */

void BspUartInit(uint32_t baudrate)
{
    GPIO_InitTypeDef  GPIO_InitStructure;
    USART_InitTypeDef USART_InitStructure;
    NVIC_InitTypeDef  NVIC_InitStructure;

    s_u8Ready = RingBufInit(&s_tRingTx, s_au8BufTx, sizeof(s_au8BufTx));

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1 | RCC_APB2Periph_GPIOB, ENABLE);

    GPIO_InitStructure.GPIO_Pin   = LOG_TX_PIN;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_AF_PP;
    GPIO_Init(LOG_TX_PORT, &GPIO_InitStructure);

    USART_InitStructure.USART_BaudRate            = baudrate;
    USART_InitStructure.USART_WordLength          = USART_WordLength_8b;
    USART_InitStructure.USART_StopBits            = USART_StopBits_1;
    USART_InitStructure.USART_Parity              = USART_Parity_No;
    USART_InitStructure.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    USART_InitStructure.USART_Mode                = USART_Mode_Tx;
    USART_Init(USART1, &USART_InitStructure);

    USART_ITConfig(USART1, USART_IT_TXE, DISABLE);              /* 无数据时不触发 TXE 中断 */
    USART_ClearFlag(USART1, USART_FLAG_TC | USART_FLAG_RXNE);   /* 清掉上电残留标志 */
    USART_Cmd(USART1, ENABLE);

    NVIC_InitStructure.NVIC_IRQChannel                   = USART1_IRQn;
    NVIC_InitStructure.NVIC_IRQChannelPreemptionPriority = 0;
    NVIC_InitStructure.NVIC_IRQChannelSubPriority       = 0;
    NVIC_InitStructure.NVIC_IRQChannelCmd               = ENABLE;
    NVIC_Init(&NVIC_InitStructure);
}

/* ========================================================================== *
 *  发送接口
 * ========================================================================== */

void BspUartSendByte(uint8_t u8Data)
{
    BspUartSendBuf(&u8Data, 1u);
}

void BspUartSendBuf(const uint8_t *pu8Data, uint32_t u32Len)
{
    uint32_t u32Push;

    if ((pu8Data == NULL) || (u32Len == 0u) || (s_u8Ready == 0u))
    {
        return;
    }

    while (u32Len > 0u)
    {
        u32Push = RingBufPush(&s_tRingTx, pu8Data, u32Len);
        if (u32Push > 0u)
        {
            USART_ITConfig(USART1, USART_IT_TXE, ENABLE);   /* 有新数据，启动发送中断 */
            pu8Data += u32Push;
            u32Len  -= u32Push;
        }
        /* u32Push == 0 表示缓冲区已满：等待 TXE 中断取走数据后再试 */
    }
}

/* ========================================================================== *
 *  发送中断
 * ========================================================================== */

static void BspUsartTxIsr(void)
{
    uint8_t u8Data;

    if (RingBufPopByte(&s_tRingTx, &u8Data) != 0u)
    {
        USART_SendData(USART1, u8Data);                     /* 写 DATAR 同时清 TXE，发完硬件再置位 */
    }
    else
    {
        USART_ITConfig(USART1, USART_IT_TXE, DISABLE);      /* 缓冲区空：关闭中断，避免空转 */
    }
}

void USART1_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void USART1_IRQHandler(void)
{
    if (USART_GetITStatus(USART1, USART_IT_TXE) == SET)
    {
        BspUsartTxIsr();
    }
}

/* ========================================================================== *
 *  newlib printf 重定向
 * ========================================================================== */

__attribute__((used))
int _write(int fd, char *buf, int size)
{
    (void)fd;

    if ((buf == NULL) || (size <= 0))
    {
        return 0;
    }

    BspUartSendBuf((const uint8_t *)buf, (uint32_t)size);

    return size;
}
