/********************************** (C) COPYRIGHT *******************************
 * File Name          : main.c
 * Brief              : pd-spoofing (CH32X035G8U6) 主程序
 *********************************************************************************
 * Copyright (c) 2021 Nanjing Qinheng Microelectronics Co., Ltd.
 * Attention: This software (modified or not) and binary are used for
 * microcontroller manufactured by Nanjing Qinheng Microelectronics.
 *******************************************************************************/

#include "user_global.h"

#include "UserBsp/bsp_iwdg.h"
#include "UserBsp/bsp_gpio.h"
#include "UserBsp/bsp_time.h"
#include "UserBsp/bsp_adc.h"
#include "UserBsp/bsp_ws2812.h"
#include "UserBsp/bsp_spi.h"
#include "UserBsp/bsp_uart.h"

#include "UserDev/button/dev_button.h"
#include "UserDev/st7789v/dev_st7789v.h"
#include "UserDev/sensor/dev_sensor.h"

#include "UserApp/user_system.h"
#include "UserApp/user_display.h"
#include "UserApp/user_sensor.h"
#include "UserApp/user_pd.h"
#include "UserApp/button/user_button.h"


/**
 * @brief  打印上一次的复位来源，读完清掉
 * @note   要在别的初始化之前调，而且只能调一次：标志是"粘"的，
 *         读完必须清，否则每次上电都会把老账重报一遍。
 *         POR 和 PIN 在上电时通常一起置位，多条都打出来是正常的。
 */
static void System_PrintResetReason(void)
{
    if (RCC_GetFlagStatus(RCC_FLAG_PORRST) != RESET)
    {
        printf("reset: POR\r\n");       /* 上电复位 */
    }
    if (RCC_GetFlagStatus(RCC_FLAG_PINRST) != RESET)
    {
        printf("reset: PIN\r\n");       /* 复位脚：上电或按了复位键 */
    }
    if (RCC_GetFlagStatus(RCC_FLAG_IWDGRST) != RESET)
    {
        printf("reset: IWDG\r\n");      /* 独立看门狗：上一次多半是卡死了 */
    }
    if (RCC_GetFlagStatus(RCC_FLAG_WWDGRST) != RESET)
    {
        printf("reset: WWDG\r\n");      /* 窗口看门狗 */
    }
    if (RCC_GetFlagStatus(RCC_FLAG_SFTRST) != RESET)
    {
        printf("reset: SOFT\r\n");      /* 软件复位 */
    }
    if (RCC_GetFlagStatus(RCC_FLAG_LPWRRST) != RESET)
    {
        printf("reset: LPWR\r\n");      /* 低功耗复位 */
    }

    RCC_ClearFlag();
}


/**
 * @brief  系统初始化
 */
static void System_Init(void)
{
    /* 时钟与延时 */
    NVIC_PriorityGroupConfig(NVIC_PriorityGroup_1);
    SystemCoreClockUpdate();
    Delay_Init();

    BspUartInit(115200);

    printf("           _                              __ _             \r\n");
    printf(" _ __   __| |      ___ _ __   ___   ___  / _(_)_ __   __ _ \r\n");
    printf("| '_ \\ / _` |_____/ __| '_ \\ / _ \\ / _ \\| |_| | '_ \\ / _` |\r\n");
    printf("| |_) | (_| |_____\\__ \\ |_) | (_) | (_) |  _| | | | | (_| |\r\n");
    printf("| .__/ \\__,_|     |___/ .__/ \\___/ \\___/|_| |_|_| |_|\\__, |\r\n");
    printf("|_|                   |_|                            |___/ \r\n");

    printf("SYSCLK=%lu Hz ChipID=%08lx\r\n",
           (unsigned long)SystemCoreClock, (unsigned long)DBGMCU_GetCHIPID());
    printf("\rby:YJRQZ777\r\n");

    System_PrintResetReason();
}
/**
 * @brief  初始化
 */
static void User_Init(void)
{   
    log_set_level(LOG_DEBUG);

    log_debug("Init begin");

    BspIwdgInit(IWDG_Prescaler_32, 4000);   // 2.7s IWDG reset
    BspGpioInit();
    BspGpioSetVout(0u);                     /* 上电不带后级负载；输出要等用户长按 KEY3 触发 */
    BspTimeInit();
    BspWs2812Init();
    BspAdcInit();

    BspSpiInit();
    // BspGpioSetVout(1);
    
    DevSt7789vInit();
// log_debug("ADC raw vout=%u ibus=%u", 1, 1);
// log_info("VBUS=%u mV, VOUT=%.3f V", 1, 1.1);
// log_warn("VBUS %u mV 低于门限", 1);
// log_error("PD 协商超时, state=%d", 1);
// log_fatal("IWDG 复位前现场: ...");
    log_debug("Init OK");

    // {
    //     static const uint8_t au8Grb[12] = { 0u,255u,0u,  0u,255u,0u,  0u,255u,0u,  0u,255u,0u }; /* 4 颗全绿 */
    //     (void)BspWs2812LoadBytes(au8Grb, 12u);
    //     (void)BspWs2812Show();
    // }
}


/*********************************************************************
 * @fn      main
 *
 * @brief   主程序：Protothread 时间片任务调度
 *
 * @return  none
 */
int main(void)
{
    System_Init();
    User_Init();
    while (1)
    {
        PT_TASK_REG(0, BspIwdgTask);
        PT_TASK_REG(1, UserSystemTask);
        PT_TASK_REG(2, DevSensorTask);
        PT_TASK_REG(3, UserDisplayTask);
        PT_TASK_REG(4, UsrButtonTask);
        PT_TASK_REG(5, DevSt7789vTask);
        PT_TASK_REG(6, UserPdTask);
        
    }
}
