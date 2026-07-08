/*
 * SPDX-FileCopyrightText: 2021 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 *
 * 精简版: 传感器数据采集 + BLE 通知 + 主机命令接收
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * DEFINES
 ****************************************************************************************
 */

/* 传感器数据最大长度 */
#define SPP_DATA_MAX_LEN            (512)
/* 主机下发的命令最大长度 */
#define SPP_CMD_MAX_LEN             (20)

/* GATT 属性表索引 */
enum {
    SPP_IDX_SVC,                    /* 服务声明 */

    SPP_IDX_SPP_DATA_NOTIFY_CHAR,   /* 数据通知特征值 - 声明 */
    SPP_IDX_SPP_DATA_NTY_VAL,       /* 数据通知特征值 - 值 */
    SPP_IDX_SPP_DATA_NTF_CFG,       /* 数据通知特征值 - CCCD 描述符 */

    SPP_IDX_SPP_COMMAND_CHAR,       /* 命令接收特征值 - 声明 */
    SPP_IDX_SPP_COMMAND_VAL,        /* 命令接收特征值 - 值 */

    SPP_IDX_NB,
};
