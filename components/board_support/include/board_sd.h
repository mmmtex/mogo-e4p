/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 小纸 Pico SDMMC 探测、挂载、格式化。
 *
 * Read Pico SDMMC probe, mount, and format.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool present;
    bool mounted;
    bool needs_format;
    char name[8];
    char identity[40]; ///< 只读CID身份，供书库隔离；未挂载时为空。/ Read-only CID identity for library isolation; empty when unmounted.
    uint64_t capacity_bytes;
    // capacity 是物理卡大小；已用/可用只按挂载的文件系统统计。
    // Physical card size is separate from the mounted filesystem's usable capacity.
    uint64_t filesystem_bytes;
    uint64_t free_bytes;
    bool space_valid;
    esp_err_t space_error;
    esp_err_t error;
} board_sd_info_t;

/// 首次无卡开机后插卡可重新探测；已挂载卡拔出失效仍须显式 remount。
/// / Probe a first insertion after an empty boot; a removed mounted card still needs explicit remount.
esp_err_t board_sd_start_probe(void);
/// 查询有效 CD 并锁存拔卡失效；检测通信失败保留快照。重新插入须显式 remount。
/// / Latch removal only from valid CD; detection I/O failure preserves snapshots. Reinsertion needs explicit remount.
esp_err_t board_sd_get_info(board_sd_info_t* info);
/// 等后台探测结束（信号量）；探测未在跑时立即返回当前状态。开机恢复路径用它替掉固定 3 秒轮询。
/// / Wait for the background probe on a semaphore; return the current state at once when no probe runs. The boot resume path uses it instead of a fixed 3-second poll.
esp_err_t board_sd_wait_ready(uint32_t timeout_ms);
/// 更新空间快照，不重挂载、不写卡；勿在 render 中调用。
/// Refresh allocation statistics without remounting or writing; never call from render.
esp_err_t board_sd_refresh_space(void);
/// 调用前关闭所有字体、阅读及上传句柄；这是拔卡失效后恢复挂载的唯一入口。
/// / Close all font, reader and upload handles first; this is the only recovery entry after removal invalidation.
esp_err_t board_sd_remount(void);
/// 仅显式用户确认后调用；失效挂载必须先 remount，绝不自动建议格式化拔出的卡。
/// / Explicit user confirmation only; an invalidated mount needs remount first, never a removal-triggered format suggestion.
esp_err_t board_sd_format(void);
/// 已挂载则卸载落盘。探测未完成返回 ESP_ERR_NOT_FINISHED。
/// / Unmount if mounted so writes land. ESP_ERR_NOT_FINISHED while probing.
esp_err_t board_sd_sync(void);
/// 关机/深睡前停卡：先卸载落盘，再释放 SDMMC 主机并把卡侧引脚压低，压掉卡与控制器的
/// 待机电流。调用前须关闭所有字体、阅读及上传句柄；任一环节失败保持原挂载，绝不留下
/// 只拆除一半的会话。浅睡不使用本接口，唤醒重建链仍走原有流程。
/// / Park before power-down: unmount so writes land, release the SDMMC host, then drive the
/// card-side pins low to cut card and controller standby current. Close every font/reader/upload
/// handle first; any failure keeps the existing mount instead of leaving a half-torn session.
/// Light sleep does not use this entry and keeps its original wake chain.
esp_err_t board_sd_park(void);
/// 停卡失败后的恢复入口：放开引脚并重新探测挂载，语义同 board_sd_remount。
/// / Recovery after a failed park: release the held pins and probe-mount again, same contract as board_sd_remount.
esp_err_t board_sd_restore(void);

#ifdef __cplusplus
}
#endif
