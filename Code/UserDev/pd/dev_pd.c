/**
 * @file dev_pd.c
 * @brief   USB-PD sink 协议层（Device）：报文编解码、能力报文解析、协商状态机
 *******************************************************************************
 * @note    移植自 tools/EVT/EXAM/USBPD/USBPD_SNK（WCH 官方 sink 例程）的
 *          PD_Main_Proc / PD_Load_Header / PD_PDO_Analyse / PDO_Request，按分层重写：
 *            - 收发只走 bsp_pdsink.h，USBPD 寄存器一个都不碰；
 *            - 例程的 PD_Ctl 收成下面这组 static 变量，上层拿不到句柄；
 *            - 例程的 Tmr_Ms_Dlt 改成调用次数计数，单位是 DEV_PD_SERVICE_MS；
 *            - 例程的 printf 全部去掉，状态通过 DevPdGetState() 给上层；
 *            - 例程的 PD_Detect 挪到 BSP 的 BspPdDetectCc()，本层只做防抖和判定。
 *******************************************************************************
  * @author 段志炫
 * @date 2026-10-15
 * @version 0.1.1
 * @par 修改记录
 * 2026-10-15 按项目规范补充中文 Doxygen 注释。
 */

#include "dev_pd.h"
#include "UserBsp/bsp_pdsink.h"
#include "UserDev/sensor/dev_sensor.h"
/* ---- 模块内部上下文（按用途分成四组） ---- */

/** @brief 能力报文与档位表：当前一份 + 上一份，用来判断内容有没有变
 *  @note  可调档（PPS）不进 atPdo，只把"有没有"记在 u8HasPps 里。 */
typedef struct
{
    tDevPdPdoDef tPdo[DEV_PD_PDO_MAX];      /* 解析出来的固定档表 */
    tDevPdPdoDef tPdoOld[DEV_PD_PDO_MAX];   /* 上一份，和这一份比对 */
    uint32_t     u32Raw[DEV_PD_PDO_MAX];    /* 能力报文原始 32 位字（诊断用） */
    uint8_t      u8Count;                    /* 表里有几档 */
    uint8_t      u8CountOld;                 /* 上一份有几档 */
    uint8_t      u8HasPps;                   /* 1 = 报文里有可调档 */
    uint8_t      u8HasPpsOld;                /* 上一份有没有可调档 */
    uint8_t      u8RawCount;                 /* 原始字存了几个 */
} tDevPdCapDef;

/** @brief 协商状态：走到哪一步、要哪一档、超时与失败计数 */
typedef struct
{
    uint8_t        u8Connected;          /* 1 = CC 上确认有连接 */
    eDevPdStateDef eState;        /* 协商状态 */
    uint8_t        u8ActiveIndex; /* 生效档位在报文里的序号，0xFF = 还没有 */
    uint16_t       u16ActiveMv;   /* 生效电压（mV） */
    uint8_t        u8PendIndex;   /* 等着要发的档位序号，0 = 没有；发出后清 0 */
    uint8_t        u8ReqIndex;    /* 最近一次发出的档位序号；被拒后回退到生效档 */
    uint8_t        u8MsgId;       /* 报文 ID，3 位，0 到 7 */
    uint16_t       u16Timer;      /* 超时计数，单位 DEV_PD_SERVICE_MS */
    uint16_t       u16Holdoff;    /* 收到 Wait 后的退避计数，不为 0 时不发请求 */
    uint8_t        u8ErrCnt;      /* 本轮失败次数 */
    uint8_t        u8WaitCnt;     /* 连续收到 Wait 的次数 */
} tDevPdLinkDef;

/** @brief 收发缓冲 */
typedef struct
{
    uint8_t u8Rx[BSP_PD_FRAME_MAX];   /* 收帧缓冲，从 BSP 取过来 */
    uint8_t u8Tx[6];                  /* 发帧缓冲：2 字节头 + 最多 1 个数据对象 */
} tDevPdBufDef;

static tDevPdCapDef  tCap;    /* 能力报文与档位表 */
static tDevPdLinkDef tLink;   /* 协商状态 */
static tDevPdBufDef  tBuf;    /* 收发缓冲 */

/* ---- 内部：组报文 ---- */

/**
 * @brief  组报文头，放在 tBuf.u8Tx[0..1]
 * @param[in] u8Ext     1 = 扩展报文
 * @param[in] u8MsgType 消息类型，占 bit[4:0]
 * @note   协议版本写 01 = PD2.0；电源角色和数据角色都写 0（SINK / UFP）；
 *         消息 ID 占 bit[3:1]，只有 3 位，每成功发一条加 1 回绕。
 */
static void PdLoadHeader(uint8_t u8Ext, uint8_t u8MsgType)
{
    tBuf.u8Tx[0] = (uint8_t)(u8MsgType & 0x1Fu);
    tBuf.u8Tx[0] |= 0x40u;                              /* bit[7:6] = 01，PD2.0 */

    tBuf.u8Tx[1] = (uint8_t)(tLink.u8MsgId << 1);             /* bit[3:1] 消息 ID */
    if (u8Ext != 0u)
    {
        tBuf.u8Tx[1] |= 0x80u;                          /* bit15 扩展报文 */
    }
}

/**
 * @brief  把组好的报文发出去
 * @param[in] u8DataLen 数据对象字节数，0 或 4
 * @retval E_OK    已发出（BSP_PD_TX_WAIT_GOODCRC = 1 时表示对端已回 GoodCRC）
 * @retval E_ERROR 重发完仍未成功
 * @note   发送与重发在 BSP 的 BspPdSend() 里，本函数只管组报文和记 ID。
 *         重发时消息 ID 必须不变，对端才认得出是重发，所以 ID 只在成功后加。
 */
static eStatusDef PdSend(uint8_t u8DataLen)
{
    eStatusDef eRet;

    tBuf.u8Tx[1] |= (uint8_t)((u8DataLen / 4u) << 4);   /* bit[6:4] 数据对象个数 */

    eRet = BspPdSend(tBuf.u8Tx, (uint8_t)(2u + u8DataLen));
    if (eRet == E_OK)
    {
        tLink.u8MsgId = (uint8_t)((tLink.u8MsgId + 1u) & 0x07u);
        return E_OK;
    }
    if (eRet == E_BUSY)
    {
        return E_BUSY;
    }

    log_warn("PD tx failed, type %u", (unsigned)(tBuf.u8Tx[0] & 0x1Fu));   /* 重发完仍未成功 */
    return E_ERROR;
}

/* ---- 内部：解报文 ---- */

/**
 * @brief  取出一个 PDO 的原始 32 位字
 * @param[in] pu8Cap  PDO 数组首地址
 * @param[in] u8Index 在能力报文里的序号，从 1 开始
 * @return 组装好的 32 位字（线上是小端）
 * @note   型号判定看 bit[31:30]（00 固定、01 电池、10 可变、11 可调）；
 *         可调档里 bit[29:28] 是子类型，PPS 为 00。
 *         诊断日志也用它，保证打印的和解析的是同一个值。
 */
static uint32_t PdPdoRaw(const uint8_t *pu8Cap, uint8_t u8Index)
{
    const uint8_t *pu8 = &pu8Cap[(uint16_t)(u8Index - 1u) * 4u];
    uint32_t u32Raw;

    u32Raw  = (uint32_t)pu8[0];
    u32Raw |= ((uint32_t)pu8[1] << 8);
    u32Raw |= ((uint32_t)pu8[2] << 16);
    u32Raw |= ((uint32_t)pu8[3] << 24);

    return u32Raw;
}

/**
 * @brief  解析一个 PDO，算出电压和电流
 * @param[in]  u8Index 在能力报文里的序号，从 1 开始
 * @param[in]  pu8Cap  PDO 数组首地址
 * @param[out] ptPdo   解析结果
 * @note   PD 的数据对象在线上是小端，先拼成一个 32 位数再按位段取。
 */
static void PdPdoParse(uint8_t u8Index, const uint8_t *pu8Cap, tDevPdPdoDef *ptPdo)
{
    uint32_t u32Raw = PdPdoRaw(pu8Cap, u8Index);

    ptPdo->u8PdoIndex = u8Index;
    ptPdo->eType = (eDevPdPdoTypeDef)((u32Raw >> 30) & 0x03u);   /* bit[31:30] 电源类型 */

    if (ptPdo->eType == E_DEV_PD_PDO_APDO)
    {
        /* 可调档 PPS：bit[24:17] 最大电压、bit[16:8] 最小电压（100mV）、bit[7:0] 最大电流（50mA） */
        ptPdo->u16MaxVoltageMv = (uint16_t)(((u32Raw >> 17) & 0xFFu) * 100u);
        ptPdo->u16MinVoltageMv = (uint16_t)(((u32Raw >> 8) & 0x1FFu) * 100u);
        ptPdo->u16MaxCurrentMa = (uint16_t)((u32Raw & 0xFFu) * 50u);
    }
    else
    {
        /* 固定档：bit[19:10] 电压（50mV 一档）、bit[9:0] 最大电流（10mA 一档） */
        ptPdo->u16MinVoltageMv = (uint16_t)(((u32Raw >> 10) & 0x3FFu) * 50u);
        ptPdo->u16MaxVoltageMv = ptPdo->u16MinVoltageMv;
        ptPdo->u16MaxCurrentMa = (uint16_t)((u32Raw & 0x3FFu) * 10u);
    }
}

/**
 * @brief  保存并解析能力报文
 * @param[in] u8Len 收到的帧总长，含尾部 4 字节 CRC
 * @retval 1 档位表跟上次不一样；0 没变化或者帧无效
 * @note   可调档（PPS）不放进换档表 —— 请求它的报文格式和固定档不一样，
 *         这里只把"有没有 PPS"记下来给上层看。换档表里全是固定档。
 *         源端会周期性重发能力报文，内容没变时靠返回值让上层别刷日志。
 */
static uint8_t PdSaveSrcCap(uint8_t u8Len)
{
    tDevPdPdoDef tPdo;
    uint8_t u8Ndo;
    uint8_t u8Changed;
    uint8_t i;

    u8Ndo = (uint8_t)((tBuf.u8Rx[1] >> 4) & 0x07u);     /* 报文头 bit[14:12] 数据对象个数 */
    if (u8Ndo == 0u)
    {
        tCap.u8Count = 0u;
        tCap.u8HasPps   = 0u;
        return 0u;
    }
    if (u8Ndo > (uint8_t)DEV_PD_PDO_MAX)
    {
        u8Ndo = (uint8_t)DEV_PD_PDO_MAX;
    }
    if ((uint8_t)(2u + (u8Ndo * 4u)) > (uint8_t)(u8Len - 4u))
    {
        return 0u;                                  /* 帧长不够，丢弃 */
    }

    tCap.u8Count = 0u;
    tCap.u8HasPps   = 0u;
    tCap.u8RawCount = u8Ndo;                          /* 诊断：原始字一并存下来 */

    for (i = 0u; i < u8Ndo; i++)
    {
        tCap.u32Raw[i] = PdPdoRaw(&tBuf.u8Rx[2], (uint8_t)(i + 1u));
        PdPdoParse((uint8_t)(i + 1u), &tBuf.u8Rx[2], &tPdo);

        if (tPdo.eType == E_DEV_PD_PDO_APDO)
        {
            tCap.u8HasPps = 1u;                          /* 支持可调档 */
            continue;
        }

        if (tCap.u8Count < (uint8_t)DEV_PD_PDO_MAX)
        {
            tCap.tPdo[tCap.u8Count] = tPdo;
            tCap.u8Count++;
        }
    }

    u8Changed = 0u;
    if ((tCap.u8Count != tCap.u8CountOld) || (tCap.u8HasPps != tCap.u8HasPpsOld))
    {
        u8Changed = 1u;
    }
    else if (memcmp(tCap.tPdo, tCap.tPdoOld, (uint16_t)tCap.u8Count * sizeof(tDevPdPdoDef)) != 0)
    {
        u8Changed = 1u;
    }

    if (u8Changed != 0u)                            /* 变了才更新基准 */
    {
        memcpy(tCap.tPdoOld, tCap.tPdo, sizeof(tCap.tPdo));
        tCap.u8CountOld = tCap.u8Count;
        tCap.u8HasPpsOld   = tCap.u8HasPps;
    }

    return u8Changed;
}

/**
 * @brief  按报文序号在当前档位表里找档位
 * @param[in] u8PdoIndex 能力报文里的序号，从 1 开始
 * @return 档位指针；不在表里返回 0
 * @note   序号不等于数组下标加 1：PPS 档不进表，所以必须查。
 */
static const tDevPdPdoDef *PdFindPdo(uint8_t u8PdoIndex)
{
    uint8_t i;

    if (u8PdoIndex == 0u)
    {
        return 0;
    }

    for (i = 0u; i < tCap.u8Count; i++)
    {
        if (tCap.tPdo[i].u8PdoIndex == u8PdoIndex)
        {
            return &tCap.tPdo[i];
        }
    }

    return 0;
}

/**
 * @brief  收到能力报文、上层又没挑档时，当场要哪一档
 * @note   优先沿用最近一次请求的档位：源端在契约建立后重发能力报文（或
 *         Soft Reset 之后），不能把正在用的 20V 悄悄换回 5V。没有可沿用的才要第一档。
 */
static uint8_t PdDefaultIndex(void)
{
    if (PdFindPdo(tLink.u8ReqIndex) != 0)
    {
        return tLink.u8ReqIndex;
    }

    return tCap.tPdo[0].u8PdoIndex;
}

/**
 * @brief  发 Soft Reset，回到"等能力报文"
 * @note   协议层复位时消息 ID 归零。源端回 Accept 后会重发能力报文，
 *         由 PdHandleMsg() 当场发 Request 接上。档位表清空，让"等能力报文"的
 *         超时与重试逻辑接管；生效档位作废，上层据此先断开输出。
 */
static void PdSoftReset(void)
{
    tCap.u8Count        = 0u;
    tLink.u8ActiveIndex = 0xFFu;
    tLink.u16ActiveMv   = 0u;
    tLink.u16Timer      = 0u;
    tLink.eState        = E_DEV_PD_WAIT_SRC_CAP;
    tLink.u8MsgId       = 0u;

    PdLoadHeader(0u, DEF_TYPE_SOFT_RESET);
    if (PdSend(0u) != E_OK)
    {
        BspPdPhyReset();                            /* 连 Soft Reset 都发不出去：本地 PHY 重来 */
    }
}

/**
 * @brief PdTryRequest 接口处理函数。
无输入参数。
 * @return 无返回值。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
static void PdTryRequest(void);

/** @brief 处理一条收到的报文 */
static void PdHandleMsg(uint8_t u8Len)
{
    uint8_t u8Type = (uint8_t)(tBuf.u8Rx[0] & 0x1Fu);   /* bit[4:0] 消息类型 */
    uint8_t u8Changed;
    uint8_t i;

    switch (u8Type)
    {
        case DEF_TYPE_SRC_CAP:
            tLink.u8ErrCnt = 0u;
            u8Changed = PdSaveSrcCap(u8Len);

            if (tCap.u8Count != 0u)
            {
                tLink.eState = E_DEV_PD_WAIT_SRC_CAP;     /* 档位表有了，紧接着在这里发 Request */
                tLink.u16Timer = 0u;

                /* 关键：源端要求受电端在 tSenderResponse（24 到 30ms）内把 Request
                   发出去，超时它就判定协议出错并撤掉 VBUS（本板 3V3 从 VBUS 变来，
                   一撤就整板掉电）。所以这里第一件事就是发 Request：
                     - 上层没有待发档位时，沿用上一次请求的档位，没有才要第一档（5V）；
                     - 源端重新发能力报文说明它在等回复，Wait 的退避作废；
                     - 任何打印都放在发送之后，日志一行就要几毫秒，放前面会吃掉整个窗口。 */
                if (PdFindPdo(tLink.u8PendIndex) == 0)
                {
                    tLink.u8PendIndex = PdDefaultIndex();
                }
                tLink.u16Holdoff = 0u;
                tLink.u8WaitCnt  = 0u;
                PdTryRequest();

                if (u8Changed == 0u)
                {
                    break;                          /* 源端周期性重发，内容没变，不刷日志 */
                }

                log_info("PD support: yes, %u pdo, pps %u",
                         (unsigned)tCap.u8Count, (unsigned)tCap.u8HasPps);

                /* 诊断：把能力报文的原始 32 位字打出来，用来核对档位类型。
                   型号看 bit[31:30]：00 固定、01 电池、10 可变、11 可调；
                   可调档再看子类型 bit[29:28]，PPS 是 00。
                   这段必须放在 Request 之后：前面几毫秒属于源端的响应窗口。 */
                {
                    char    acRaw[((uint16_t)DEV_PD_PDO_MAX * 9u) + 1u];
                    uint8_t u8Pos = 0u;
                    uint8_t u8Idx;

                    for (u8Idx = 0u; u8Idx < tCap.u8RawCount; u8Idx++)
                    {
                        u8Pos = (uint8_t)(u8Pos + (uint8_t)sprintf(&acRaw[u8Pos], "%08lX ",
                                                                   (unsigned long)tCap.u32Raw[u8Idx]));
                    }
                    acRaw[u8Pos] = '\0';
                    log_info("PD srccap raw %s", acRaw);
                }
            }
            else
            {
                log_warn("PD support: src cap has no fixed pdo");
            }
            break;

        case DEF_TYPE_ACCEPT:
            if (tLink.eState == E_DEV_PD_WAIT_ACCEPT)
            {
                tLink.eState = E_DEV_PD_WAIT_PS_RDY;
                tLink.u16Timer = 0u;
            }
            break;

        case DEF_TYPE_PS_RDY:
            if (tLink.eState == E_DEV_PD_WAIT_PS_RDY)
            {
                const tDevPdPdoDef *ptPdo = PdFindPdo(tLink.u8ReqIndex);

                tLink.eState = E_DEV_PD_READY;
                tLink.u8ActiveIndex = tLink.u8ReqIndex;
                tLink.u16ActiveMv = (ptPdo != 0) ? ptPdo->u16MinVoltageMv : 0u;
                tLink.u8WaitCnt = 0u;
                /* u8PendIndex 不动：协商进行中上层新挑的档位还在里面，
                   到 READY 后由 PdTryRequest() 接着发，不能在这里吞掉 */

                /* 档位表放在契约成立后再打：协商关键窗口内的每一毫秒都要留给报文 */
                for (i = 0u; i < tCap.u8Count; i++)
                {
                    log_info("  pdo %u: %u mV, %u mA",
                             (unsigned)tCap.tPdo[i].u8PdoIndex,
                             (unsigned)tCap.tPdo[i].u16MinVoltageMv,
                             (unsigned)tCap.tPdo[i].u16MaxCurrentMa);
                }
            }
            break;

        case DEF_TYPE_REJECT:
        case DEF_TYPE_WAIT:
            if (tLink.eState != E_DEV_PD_WAIT_ACCEPT)
            {
                break;                              /* 只认对我们 Request 的回复 */
            }

            /* 被拒或让等时，旧契约仍然有效：有契约就回 READY，没有才算 ERROR。
               两种状态下都还能再发 Request，不会卡死。 */
            {
                uint8_t u8Denied = tLink.u8ReqIndex;

                tLink.eState     = (tLink.u8ActiveIndex != 0xFFu) ? E_DEV_PD_READY : E_DEV_PD_ERROR;
                tLink.u8ReqIndex = (tLink.u8ActiveIndex != 0xFFu) ? tLink.u8ActiveIndex : 0u;
                tLink.u16Timer   = 0u;

                /* Wait = 源端暂时给不了：隔 tSinkRequest 再请求同一档，最多重试几次。
                   上层在这期间又挑了别的档就以上层为准。 */
                if ((u8Type == DEF_TYPE_WAIT) && (tLink.u8WaitCnt < (uint8_t)DEV_PD_REQ_TRY))
                {
                    tLink.u8WaitCnt++;
                    if (tLink.u8PendIndex == 0u)
                    {
                        tLink.u8PendIndex = u8Denied;
                    }
                    tLink.u16Holdoff = (uint16_t)DEV_PD_T_SINK_REQUEST;
                }

                log_warn("PD request pdo%u %s, state %u", (unsigned)u8Denied,
                         (u8Type == DEF_TYPE_WAIT) ? "wait" : "rejected", (unsigned)tLink.eState);
            }
            break;

        case DEF_TYPE_SOFT_RESET:
            /* 对端要求软复位：协议层复位（消息 ID 归零），回 Accept，然后重新等能力报文。
               档位表清空，源端迟迟不重发时由"等能力报文"的超时逻辑发 Soft Reset 催它。 */
            tLink.u8MsgId = 0u;
            PdLoadHeader(0u, DEF_TYPE_ACCEPT);
            (void)PdSend(0u);
            tCap.u8Count        = 0u;
            tLink.u8ActiveIndex = 0xFFu;
            tLink.u16ActiveMv   = 0u;
            tLink.eState        = E_DEV_PD_WAIT_SRC_CAP;
            tLink.u16Timer      = 0u;
            break;

        case DEF_TYPE_GET_SNK_CAP:
            /* 对端问我们的受电能力：现在没有真实档位表，直接拒 */
            PdLoadHeader(0u, DEF_TYPE_REJECT);
            (void)PdSend(0u);
            break;

        default:
            log_info("PD rx type %u len %u", (unsigned)u8Type, (unsigned)u8Len);
            break;                                  /* 其它类型先只记一笔，方便看对端发了什么 */
    }
}

/**
 * @brief  把待发的档位发成 Request
 * @note   注意：本函数会往 CC 上发报文，是本板唯一会惊动源端的地方。
 *         可以发的状态：等能力报文（首次协商）、READY（换档）、ERROR 且档位表还在（从
 *         被拒或发送失败里恢复）。协商进行中（等 Accept / PS_RDY）不发，待发档位留到下一轮。
 */
static void PdTryRequest(void)
{
    const tDevPdPdoDef *ptPdo;
    eStatusDef eStatus;
    uint32_t u32Rdo;
    uint16_t u16Current;

    if ((tLink.u8PendIndex == 0u) || (tLink.u16Holdoff != 0u))
    {
        return;
    }
    if ((tLink.eState != E_DEV_PD_WAIT_SRC_CAP) &&
        (tLink.eState != E_DEV_PD_READY) &&
        ((tLink.eState != E_DEV_PD_ERROR) || (tCap.u8Count == 0u)))
    {
        return;
    }

    ptPdo = PdFindPdo(tLink.u8PendIndex);            /* 序号必须在解析出来的表里 */
    if (ptPdo == 0)
    {
        return;                                     /* 表还没来（或已清空），留着等下一份能力报文 */
    }

    /* 固定档 RDO：bit[31:28] 位置，bit25 USB communications capable，
     * bit24 No USB Suspend，bit[19:10] 工作电流，bit[9:0] 最大电流。
     * 官方 WCH Sink 例程的最高字节固定带 0x03；之前漏掉 bit25/bit24，
     * 部分充电器会在收到 Request 后直接复位供电。 */
    u16Current = (uint16_t)(ptPdo->u16MaxCurrentMa / 10u);
    u32Rdo  = ((uint32_t)tLink.u8PendIndex << 28);
    u32Rdo |= (1UL << 25);                            /* USB communications capable */
    u32Rdo |= (1UL << 24);                            /* No USB Suspend */
    u32Rdo |= ((uint32_t)u16Current & 0x3FFu);
    u32Rdo |= (((uint32_t)u16Current & 0x3FFu) << 10);

    PdLoadHeader(0u, DEF_TYPE_REQUEST);
    tBuf.u8Tx[2] = (uint8_t)(u32Rdo & 0xFFu);           /* 数据对象小端 */
    tBuf.u8Tx[3] = (uint8_t)((u32Rdo >> 8) & 0xFFu);
    tBuf.u8Tx[4] = (uint8_t)((u32Rdo >> 16) & 0xFFu);
    tBuf.u8Tx[5] = (uint8_t)((u32Rdo >> 24) & 0xFFu);

    /* 先把 Request 发出去，再打日志：这几毫秒属于源端的响应窗口，不能花在串口上 */
    eStatus = PdSend(4u);
    if (eStatus == E_BUSY)
    {
        return;                                     /* PHY 正忙着回 GoodCRC，下一拍再试 */
    }

    log_info("PD request pdo%u %umA rdo=%08lX tx=%02X %02X %02X %02X %02X %02X %s",
             (unsigned)tLink.u8PendIndex, (unsigned)ptPdo->u16MaxCurrentMa,
             (unsigned long)u32Rdo,
             (unsigned)tBuf.u8Tx[0], (unsigned)tBuf.u8Tx[1],
             (unsigned)tBuf.u8Tx[2], (unsigned)tBuf.u8Tx[3],
             (unsigned)tBuf.u8Tx[4], (unsigned)tBuf.u8Tx[5],
             (eStatus == E_OK) ? "ok" : "tx fail");

    if (eStatus == E_OK)
    {
        tLink.u8ReqIndex = tLink.u8PendIndex;
        tLink.u8PendIndex = 0u;                     /* 已发出；此后上层再挑的档位重新登记 */
        tLink.eState = E_DEV_PD_WAIT_ACCEPT;
        tLink.u16Timer = 0u;
        tLink.u8ErrCnt = 0u;
    }
    else
    {
        tLink.u8ErrCnt++;
        if (tLink.u8ErrCnt > (uint8_t)DEV_PD_REQ_TRY)
        {
            tLink.eState = E_DEV_PD_ERROR;
            tLink.u8PendIndex = 0u;                 /* 放弃这次请求，ERROR 下不自动反复重发，由上层决定 */
            tLink.u8ErrCnt = 0u;
        }
    }
}

/* ---- 公共接口 ---- */

/**
 * @brief DevPdInit 接口处理函数。
无输入参数。
 * @return 无返回值。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
void DevPdInit(void)
{
    tLink.eState        = E_DEV_PD_IDLE;
    tLink.u8ActiveIndex = 0xFFu;
    tLink.u16ActiveMv   = 0u;
    tLink.u8PendIndex   = 0u;
    tLink.u8ReqIndex    = 0u;
    tLink.u8MsgId       = 0u;
    tLink.u16Timer      = 0u;
    tLink.u16Holdoff    = 0u;
    tLink.u8ErrCnt      = 0u;
    tLink.u8WaitCnt     = 0u;

    tCap.u8Count        = 0u;

    BspPdPhyInit();                                 /* PHY 的初始化由本层负责 */
}





/**
 * @brief DevPdDetectCc 接口处理函数。
无输入参数。
 * @return 无返回值。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
static void DevPdDetectCc(void)
{
    uint8_t u8Which;
    static uint8_t u8TimeCount = 0u;
    static uint8_t u8DetCnt = 0u;
    if (++ u8TimeCount < DEV_PD_DET_DIV)
    {
        return;
    }
    u8TimeCount = 0u;



    if (tLink.u8Connected != 0u)                  /* 有充电器 */
    {
        if(DevSensorGetValue(E_DEV_VBUS) > 2.5f)
        {
            u8DetCnt = 0;
            return;
        }

        if (++u8DetCnt < (uint8_t)DEV_PD_DET_CONFIRM)
        {
            return;
        }
        u8DetCnt = 0;
        tLink.u8Connected    = 0u;
        tLink.u8ActiveIndex = 0xFFu;
        tLink.u16ActiveMv   = 0u;
        tLink.u8PendIndex   = 0u;
        tLink.u8ReqIndex    = 0u;
        tLink.eState        = E_DEV_PD_IDLE;
        tCap.u8Count        = 0u;                   /* 拔掉了，旧档位表不能再给界面和按键用 */
        BspPdPhyReset();
        log_info("PD disconnected");

        return;
    }



    u8Which = BspPdDetectCc();
    if (u8Which == 0u)
    {
        u8DetCnt = 0u;
        return;
    }

    if (++u8DetCnt < (uint8_t)DEV_PD_DET_CONFIRM)
    {
        return;
    }
    u8DetCnt = 0;
    
    BspPdSelectCc(u8Which);         /* 定下走哪一路 CC */
    tLink.u8Connected   = 1u;
    tCap.u8Count    = 0u;
    tLink.u8ActiveIndex = 0xFFu;
    tLink.u16ActiveMv   = 0u;
    tLink.u8PendIndex   = 0u;
    tLink.u8ReqIndex    = 0u;
    tLink.u8MsgId       = 0u;                       /* 新连接，消息 ID 从 0 开始 */
    tLink.u8ErrCnt      = 0u;
    tLink.u8WaitCnt     = 0u;
    tLink.u16Timer      = 0u;
    tLink.u16Holdoff    = 0u;
    tLink.eState        = E_DEV_PD_WAIT_SRC_CAP;
    log_info("PD connected, wait src cap");
}









/**
 * @brief DevPdService 接口处理函数。
无输入参数。
 * @return 无返回值。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
void DevPdService(void)
{
    uint8_t u8Len = 0u;

    /* 1) 有帧就取走处理 */
    if (BspPdTakeRx(tBuf.u8Rx, (uint8_t)sizeof(tBuf.u8Rx), &u8Len) == E_OK)
    {
        PdHandleMsg(u8Len);
    }

    /* 2) 超时 */
    tLink.u16Timer++;
    if (tLink.u16Holdoff != 0u)
    {
        tLink.u16Holdoff--;                         /* Wait 退避倒计时 */
    }
    if (tLink.eState == E_DEV_PD_WAIT_SRC_CAP)
    {
        /* 只有"连能力报文都还没收到"的时候才需要催和超时。
           一旦拿到表，Request 已经在 PdHandleMsg() 里当场发出去了，这里不再插手。 */
        if (tCap.u8Count == 0u)
        {
            if (tLink.u16Timer > (uint16_t)DEV_PD_T_SRCCAP)
            {
                tLink.u8ErrCnt++;
                tLink.u16Timer = 0u;
                log_warn("PD no src cap, try %u", (unsigned)tLink.u8ErrCnt);

                if (tLink.u8ErrCnt > (uint8_t)DEV_PD_REQ_TRY)
                {
                    tLink.eState = E_DEV_PD_ERROR;
                }
                else
                {
                    /* 板子带电复位时，源端认为受电端一直没拔过，上一轮契约还有效，
                       所以它不会主动重发能力报文，只复位本地 PHY 是永远等不到的。
                       受电端要重新同步，标准做法是发 Soft Reset：源端回 Accept，
                       紧接着重发一份能力报文，之后由 PdHandleMsg() 当场发 Request 接上。 */
                    PdSoftReset();
                }
            }
        }
    }
    else if (tLink.eState == E_DEV_PD_WAIT_ACCEPT)
    {
        if (tLink.u16Timer > (uint16_t)DEV_PD_T_ACCEPT)
        {
            /* 对端不理我们的 Request：以前直接进 ERROR 就再也出不来了，
               现在按协议发 Soft Reset 重新同步，源端会重发能力报文。 */
            log_warn("PD accept timeout, soft reset");
            PdSoftReset();
        }
    }
    else if (tLink.eState == E_DEV_PD_WAIT_PS_RDY)
    {
        if (tLink.u16Timer > (uint16_t)DEV_PD_T_PS_RDY)
        {
            log_warn("PD ps_rdy timeout, soft reset");
            PdSoftReset();
        }
    }
    else
    {
        /* 其它状态不判超时 */
    }

    /* 3) 该发请求就发 */
    PdTryRequest();
        /* 4) 检测 CC 线状态，处理插拔 */
    DevPdDetectCc();

}

/**
 * @brief DevPdRequestPdo 接口处理函数。
 * @param[in] u8PdoIndex 参数值，单位和范围按接口定义。
 * @return 返回状态或计算结果，具体含义见返回值定义。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
eStatusDef DevPdRequestPdo(uint8_t u8PdoIndex)
{
    uint8_t i;

    if ((u8PdoIndex == 0u) || (u8PdoIndex > (uint8_t)DEV_PD_PDO_MAX))
    {
        return E_ERROR;
    }
    if (tLink.u8Connected == 0u)
    {
        return E_ERROR;
    }

    for (i = 0u; i < tCap.u8Count; i++)               /* 必须是已经解析到的档位 */
    {
        if (tCap.tPdo[i].u8PdoIndex == u8PdoIndex)
        {
            tLink.u8PendIndex = u8PdoIndex;               /* 记下来，由 DevPdService 发出去 */
            return E_OK;
        }
    }

    return E_ERROR;
}

/**
 * @brief DevPdRestart 接口处理函数。
无输入参数。
 * @return 无返回值。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
void DevPdRestart(void)
{
    tCap.u8Count        = 0u;
    tCap.u8CountOld     = 0u;
    tCap.u8HasPpsOld    = 0u;

    tLink.u8PendIndex   = 0u;
    tLink.u8ReqIndex    = 0u;
    tLink.u8ErrCnt      = 0u;
    tLink.u8WaitCnt     = 0u;
    tLink.u16Timer      = 0u;
    tLink.u16Holdoff    = 0u;
    tLink.u8ActiveIndex = 0xFFu;
    tLink.u16ActiveMv   = 0u;
    tLink.eState        = (tLink.u8Connected != 0u) ? E_DEV_PD_WAIT_SRC_CAP : E_DEV_PD_IDLE;

    BspPdPhyReset();
}

eDevPdStateDef DevPdGetState(void)
{
    return tLink.eState;
}

/**
 * @brief DevPdGetPdoCount 接口处理函数。
无输入参数。
 * @return 返回状态或计算结果，具体含义见返回值定义。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
uint8_t DevPdGetPdoCount(void)
{
    return tCap.u8Count;
}

/**
 * @brief DevPdHasPps 接口处理函数。
无输入参数。
 * @return 返回状态或计算结果，具体含义见返回值定义。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
uint8_t DevPdHasPps(void)
{
    return tCap.u8HasPps;
}

const tDevPdPdoDef *DevPdGetPdo(uint8_t u8Index)
{
    if (u8Index >= tCap.u8Count)
    {
        return 0;
    }
    return &tCap.tPdo[u8Index];
}

/**
 * @brief DevPdGetActiveIndex 接口处理函数。
无输入参数。
 * @return 返回状态或计算结果，具体含义见返回值定义。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
uint8_t DevPdGetActiveIndex(void)
{
    return tLink.u8ActiveIndex;
}

/**
 * @brief DevPdGetActiveMv 接口处理函数。
无输入参数。
 * @return 返回状态或计算结果，具体含义见返回值定义。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
uint16_t DevPdGetActiveMv(void)
{
    return tLink.u16ActiveMv;
}

/**
 * @brief DevPdIsConnected 接口处理函数。
无输入参数。
 * @return 返回状态或计算结果，具体含义见返回值定义。
 * @note 调用时应遵循模块初始化顺序与运行上下文要求。
 */
uint8_t DevPdIsConnected(void)
{
    return tLink.u8Connected;
}
