/**
 * @file dev_sensor.c
 * @brief 传感器设备层接口与实现。
 * @author 段志炫
 * @date 2026-10-15
 * @version 0.1.1
 * @par 修改记录
 * 2026-10-15 按项目规范补充中文 Doxygen 注释。
 */
#include "dev_sensor.h"
#include "UserBsp/bsp_adc.h"

static float Vbus, Vout, Ibus, Pow;

/** @brief 三路 EMA 滤波器：状态必须跨周期保留，所以放模块级 static，只在任务首次运行时初始化一次 */
static tFilterEma tVbusFilter, tVoutFilter, tIbusFilter;

/** @brief EMA 系数：10ms 一拍时时间常数约 100ms */
#define DEV_SENSOR_EMA_ALPHA  (0.1f)



/**
 * @brief DevSensorConvertVbus 接口处理函数。
无输入参数。
 * @return 返回状态或计算结果，具体含义见返回值定义。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
float DevSensorConvertVbus(void)
{
    return BspAdcGetRaw(E_BSP_ADC_VBUS) * BOARD_VBUS_CODE_TO_V;
}

/**
 * @brief DevSensorConvertVout 接口处理函数。
无输入参数。
 * @return 返回状态或计算结果，具体含义见返回值定义。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
float DevSensorConvertVout(void)
{
    return BspAdcGetRaw(E_BSP_ADC_VOUT) * BOARD_VOUT_CODE_TO_V;
}

/**
 * @brief DevSensorConvertIbus 接口处理函数。
无输入参数。
 * @return 返回状态或计算结果，具体含义见返回值定义。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
float DevSensorConvertIbus(void)
{
    return BspAdcGetRaw(E_BSP_ADC_IBUS) * BOARD_IBUS_CODE_TO_A;
}


/**
 * @brief DevSensorGetValue 接口处理函数。
 * @param[in] chx 参数值，单位和范围按接口定义。
 * @return 返回状态或计算结果，具体含义见返回值定义。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
float DevSensorGetValue(eDevChannelDef chx)
{
    float vlaue = 0;
    switch (chx)
    {
    case E_DEV_VBUS:
        vlaue = Vbus;
        break;
    
    case E_DEV_VOUT:
        vlaue = Vout;
        break;
    case E_DEV_IBUS:
        vlaue = Ibus;
        break;
    case E_DEV_POW:
        vlaue = Pow;
        break;
    default:
        break;
    }
    return vlaue;
}


/**
 * @brief  换算并滤波一次采样结果
 * @note   滤波器状态在模块级 static 里，这里只做 Update。
 *         以前把滤波器放在栈上、每次都重新 Init，EMA 每拍都被重置成
 *         "第一个样本"，输出等于原始值，等于没滤波。
 */
static void DevSensorProcess(void)
{
    Vbus = FilterEmaUpdate(&tVbusFilter, DevSensorConvertVbus());
    Vout = FilterEmaUpdate(&tVoutFilter, DevSensorConvertVout());
    Ibus = FilterEmaUpdate(&tIbusFilter, DevSensorConvertIbus());

    Pow = Ibus * Vout;
}



/**
 * @brief DevSensorTask 接口处理函数。
无输入参数。
 * @return 返回状态或计算结果，具体含义见返回值定义。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
uint16_t DevSensorTask(void)
{
    PT_BEGIN()
    {
        (void)FilterEmaInit(&tVbusFilter, DEV_SENSOR_EMA_ALPHA);   /* 只初始化一次 */
        (void)FilterEmaInit(&tVoutFilter, DEV_SENSOR_EMA_ALPHA);
        (void)FilterEmaInit(&tIbusFilter, DEV_SENSOR_EMA_ALPHA);
    }
    while (1)
    {
        PT_WAIT_UNTIL(SNESOR_TASK_MS / OS_TICK_MS);
        (void)BspAdcReadRaw();
        DevSensorProcess();
        BspAdcStartInject();
    }
    PT_END();
}