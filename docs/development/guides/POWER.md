# S31 耗电优化 / S31 power tuning

本页记录本分支相对 mogo `v1.1.3` 增加的省电改动、边界与回退。改动移植自
[mmmtex/read-pico-reader](https://github.com/mmmtex/read-pico-reader) 的 S31 分支（commit `1a5ec78`，
其 `docs/POWER.md` 为原始说明）。

This page records the power savings this branch adds on top of mogo `v1.1.3`, their boundaries and
rollback. The changes are ported from the S31 branch of
[mmmtex/read-pico-reader](https://github.com/mmmtex/read-pico-reader) (commit `1a5ec78`; its
`docs/POWER.md` is the original write-up).

## 1. 运行时降频 / Runtime frequency scaling

- `CONFIG_PM_ENABLE=y`（`sdkconfig.defaults`），但 **不启用自动浅睡**。
- 活动时锁 320 MHz；页面静止且静默 ≥300 ms 后释放到 80 MHz，同时把主循环轮询与触摸采样从
  5 ms 放宽到 30 ms（用户 2026-12-02 要求更激进）。PMU 取空格仍是 200 ms：宿主回归把电量采样
  推进挂在这条路径上，拉长会改动状态栏刷新的既有契约，而省下的是每轮几千字节总线流量。
- 每次真实输入（触摸、按键、BLE 翻页、待切页/弹窗）立即回到 5 ms 与最高主频。
- 显示出口 `display_present_begin()` 持推屏锁，面板扫描/推屏期间强制最高主频；嵌套只计数，最外层升频。
- 浅睡仍由 `main/power/sleep.c` 的显式事务负责（关 LCD、断轨、降引脚；深睡另停卡，见 §8）；IDF 自动浅睡会绕过
  那套准备，因此保持关闭。

- `CONFIG_PM_ENABLE=y` in `sdkconfig.defaults`, with automatic light sleep **off**.
- 320 MHz while active; after ≥300 ms of quiet on a static page the CPU drops to 80 MHz and the main
  loop poll and touch sampling widen from 5 ms to 30 ms (the user asked for a more aggressive gate on
  2026-12-02). The PMU action poll stays at 200 ms: the host regression advances battery samples along
  that path and widening it would change the status-bar refresh contract for a few kilobytes of bus
  traffic per iteration.
- Real input (touch, keys, BLE page turns, pending page/dialog work) returns to 5 ms and max frequency
  immediately.
- `display_present_begin()` holds a render lock across every panel scan/present; nesting is counted and
  only the outermost acquisition raises the frequency.
- Light sleep remains owned by the explicit transaction in `main/power/sleep.c` (LCD off, rails cut,
  pins held; deep sleep additionally parks the SD card, §8). IDF automatic light sleep stays off because it
  would bypass that preparation.

## 2. BLE 重连退避 / BLE reconnect back-off

自动重连从固定 4 s 改为 4/8/16/32/60 s 指数退避（封顶 60 s）；链路真正建立、用户主动重连或
`ble_pt_reset_failure()` 清零。翻页器关掉或走出范围时，不再出现「4 s 重试 + 10 s 连接超时」的
持续扫描。

Auto-reconnect now backs off 4/8/16/32/60 s (capped at 60 s) instead of a fixed 4 s. A real link, an
explicit user reconnect or `ble_pt_reset_failure()` clears the count. A powered-off or out-of-range
remote no longer degenerates into continuous scanning from a 4 s retry plus a 10 s connect timeout.

## 3. 没有重复移植的部分 / What was deliberately not re-ported

- **锁屏待机统计与降频日志**：mogo 已有 `main/power/sleep.c` 的 `SLEEP_SUMMARY` 与
  `main/diagnostics/lock_sleep_trace.c`，不重复加一套计数。
- **离线对时失败退避**：mogo 的 `main/time/time_sync_policy.h` 已有 30 分钟失败冷却与每次开机最多
  3 次尝试，单纯的 5→60 分钟退避收益有限，且会改动已锁定的对时节奏与宿主测试，因此保持原样。
- **扩展口 I2C 连读**：上游实现本来就按单次事务读，且深睡回归按 I/O 调用序号注入故障，不改。

- **Standby accounting / frequency logs**: mogo already has `SLEEP_SUMMARY` in `main/power/sleep.c`
  and `main/diagnostics/lock_sleep_trace.c`; duplicating counters adds no value.
- **Offline clock retry back-off**: `main/time/time_sync_policy.h` already has a 30-minute failure
  cooldown and at most three attempts per boot. A 5→60 minute back-off adds little and would change a
  pinned cadence and its host tests, so it stays as shipped.
- **Combined expander read**: the upstream path already reads in one transaction, and the deep-sleep
  regression injects faults by I/O call ordinal; untouched.

## 4. 验证范围 / Verification scope

- 本分支已完成 `idf.py --preview` 的 S31 编译验证与产物核对（见 `PROVENANCE.md`）。
- 实机仍需验收：面板扫描是否出现欠载（日志 `line queue underrun`）、触摸/翻页延迟、BLE 回连时间、
  静止阅读与锁屏待机电流。
- 没有串口时，可观察 `power_policy` 启动行确认 PM 生效：
  `runtime PM 80..320 MHz, automatic light sleep off`。
- 本轮改动的宿主回归：`python3 tools/run_reader_baseline.py metalio_drivers lock_clock sleep_power loop`
  （浅睡节拍与蓝牙重试、时钟分钟对齐、触摸节拍桩）。

- This branch has been compiled and its artifacts checked with `idf.py --preview` for S31 (see
  `PROVENANCE.md`).
- Hardware acceptance is still required: panel underrun (`line queue underrun`), touch/page-turn
  latency, BLE reconnect time, static-reading and lock-screen standby current.
- Without a serial console, the `power_policy` boot line confirms PM is active:
  `runtime PM 80..320 MHz, automatic light sleep off`.

## 5. 回退 / Rollback

- 整体回退：删除 `sdkconfig.defaults` 中的 `CONFIG_PM_ENABLE=y`（`power_policy` 会打印
  `PM disabled in sdkconfig` 并保持固定主频）。
- 只在运行时钉死主频：把 `main/power/power_policy.c` 的 `APP_POWER_IDLE_MHZ` 改成 320。
- BLE 退避回退：把 `BLE_PT_RECONNECT_MAX_MS` 改回 4000，并把 `s_reconnect_fail` 的位移逻辑去掉。
- 锁屏节拍回退：把 `main/power/sleep.c` 的 `APP_LOCK_IDLE_POLL_US` 改成与 `APP_LOCK_KEY_POLL_US`
  相同即回到固定 2 s 轮询；删掉循环里 `lock_clock_next_tick_us()` 的对齐分支即回到"分钟随 2 s 轮询更新"；
  删掉 `!ble_stopped` 分支里的重试即回到"整段醒着空转"。
- 触摸节拍回退：删掉 `main/app/app_loop.c` 末尾两处 `touch_sampler_set_period_ms()` 调用即回到固定 5 ms。

- Full rollback: remove `CONFIG_PM_ENABLE=y` from `sdkconfig.defaults` (`power_policy` then logs
  `PM disabled in sdkconfig` and keeps the fixed frequency).
- Pin the frequency at runtime only: set `APP_POWER_IDLE_MHZ` in `main/power/power_policy.c` to 320.
- BLE rollback: set `BLE_PT_RECONNECT_MAX_MS` back to 4000 and drop the `s_reconnect_fail` shift.
- Locked-wait rollback: set `APP_LOCK_IDLE_POLL_US` in `main/power/sleep.c` equal to
  `APP_LOCK_KEY_POLL_US` for a fixed 2 s poll; drop the `lock_clock_next_tick_us()` alignment branch to
  return to "the minute follows the 2 s poll"; drop the retry inside `!ble_stopped` to return to
  spinning awake for the whole lock.
- Touch rollback: remove both `touch_sampler_set_period_ms()` calls at the end of
  `main/app/app_loop.c` to return to a fixed 5 ms.

## 6. 锁屏等待节拍与蓝牙拆栈重试 / Locked-wait cadence and Bluetooth teardown retry

- 兜底定时从固定 2 s 改成分段退避：2 → 4 → 8 → 16 → 30 s（封顶 `APP_LOCK_IDLE_POLL_US`），
  只有"纯定时唤醒"才延长；任何 GPIO 或其它唤醒原因立刻回到 2 s。封顶取 30 s（用户 2026-12-03 确认）
  意味着"漏掉中断"时最长盲 30 s，换来的是整夜唤醒次数的进一步压缩。
- 按键（IOE_INT）与拿起（ACC INT1）都是硬件中断唤醒，这条定时只补"漏掉中断"的一路，
  按电源键与拿起的响应不变。
- 时钟锁屏把这一觉直接对齐到下一个整分钟（`lock_clock_next_tick_us()`，上限
  `APP_LOCK_CLOCK_ALIGN_MAX_US` = 70 s），一次唤醒换一次换字，替代"每分钟醒 30 次"。
- 蓝牙拆栈失败不再让整段锁屏醒着按 2 s 空转：每 `APP_LOCK_BLE_RETRY_US`（10 s）重试一次
  `app_lifecycle_prepare_light()`，成功后立刻落到正常浅睡；失败期间保持 2 s 按键轮询节奏。
- 每次唤醒仍要读 PMU 按键与电量（`device_power_take_key_wakeup()`）并可能读加速度计，所以这条
  节拍就是浅睡之外的主要固定开销：8 小时从约 14400 次唤醒降到约 960 次（按 10 s 封顶时约 2900 次）。
  **这是按代码推算的方向，不是实测比例**：本机没有电流表和编译器，实机待机电流仍须验收。

- The fallback timer backs off 2 → 4 → 8 → 16 → 30 s (capped by `APP_LOCK_IDLE_POLL_US`) and only
  a timer-only wake extends it; any GPIO or other cause returns it to 2 s at once. The 30 s cap (user
  decision 2026-12-03) trades a 30 s blind window after a missed interrupt for fewer night wakes.
- Keys (IOE_INT) and pickup (ACC INT1) wake through hardware interrupts, so this timer only covers a
  missed interrupt; press and pickup latency is unchanged.
- The clock lock face sleeps straight to the next whole minute (`lock_clock_next_tick_us()`, capped by
  `APP_LOCK_CLOCK_ALIGN_MAX_US` = 70 s), replacing thirty wakes a minute with one.
- A failed Bluetooth teardown no longer keeps the whole lock awake on a 2 s spin: it retries
  `app_lifecycle_prepare_light()` every `APP_LOCK_BLE_RETRY_US` (10 s) and enters light sleep as soon
  as that succeeds, keeping the 2 s key poll cadence meanwhile.
- Every wake still reads the PMU key and battery and may read the accelerometer, so this cadence is the
  main fixed cost outside light sleep: eight hours of locking drops from about 14400 wakes to about
  2900. **This is a code-reasoned direction, not a measured ratio**: no ammeter or compiler is
  available here, so standby current still needs device acceptance.

## 7. 静止页面触摸采样节拍 / Touch sampling period on a static page

- 采样任务从固定 5 ms 改为两档：默认 5 ms；页面静止且静默 ≥900 ms 后放宽到 20 ms
  （`touch_sampler_set_period_ms()`，钳制 5–50 ms）。
- 一有输入立刻回到 5 ms；窗口内没有新帧沿用上一帧，按下/抬起边沿语义不变。
- 触摸芯片常开扫描与它的 I2C 事务都按这个节拍发生，静止阅读时的唤醒次数与总线访问降到约 1/4。
- 同样只是代码层面的方向；实机需要确认首点延迟与拖动跟手感没有退化。

- The sampler switches between a 5 ms default and a 20 ms step once the page has been static and quiet
  for ≥900 ms (`touch_sampler_set_period_ms()`, clamped to 5–50 ms).
- Any input returns it to 5 ms immediately; an empty window reuses the last frame, so press/release edge
  semantics are unchanged.
- The always-on chip scan and its I2C traffic follow this tick, so idle reading sees about a quarter of
  the wakeups and bus accesses.
- Also a code-level direction only: device acceptance must confirm the first-touch latency and drag
  responsiveness have not regressed.

## 8. 深睡停卡与断电断轨 / Deep-sleep card park and rail cut

- 主机深睡（`app_enter_host_sleep()`，`APP_SLEEP_DEEP`/`APP_SLEEP_OFF`）在拉低 EN 之前调
  `board_sd_park()`：先 `close_card()` 卸载落盘并释放卡对象，再 `sdmmc_host_deinit()` 关掉 SDMMC
  主机时钟，最后把 CLK/CMD/D0–D3 压低，避免休眠期间卡侧引脚悬空漏电。挂载本身失败时保留原挂载
  状态、只返回错误，不误清探测状态。
- 唤醒侧 `board_sd_restore()` 反向还原引脚，清掉 `cached_info`/`media_invalidated`/`probe_state`/
  `cd_absent_reads`，再 `board_sd_start_probe()` 重新探测挂载；按 `board_sd.h` 既有约定，调用前必须
  已关闭全部字体、阅读与上传句柄。
- 范围只覆盖深睡：浅睡（`light_sleep_wait_until()`、`app_lock_sleep_wait()`）靠 IOE/触摸/加速度
  中断唤醒，那条路径不碰 SD 卡，也不动 P05。深睡失败回滚时先 `periph_resume()` 再
  `board_sd_restore()`，避免 IOE 仍处掉电态时去挂卡。
- P05（`IO_CAM_SCR`）只在整机断电（`board_ioe_sleep(true)`）时切断，`board_ioe_wake()` 写回端口前恢复；
  浅睡不切断该轨，因为它上面还挂着未核实的负载。
- 验证边界：云端 `idf.py --preview build` 通过，宿主回归 129 套中 126 套通过（`sleep_power`、`media` 绿）；
  待机电流与唤醒后 TF 卡是否可读尚未在真机验收，收益只是代码推算的方向。
- 回退：删掉 `app_enter_host_sleep()` 里的两处调用即回到旧行为，`board_sd_park/restore` 接口本身
  不改变既有挂载语义。

- The host deep sleep (`app_enter_host_sleep()`, `APP_SLEEP_DEEP`/`APP_SLEEP_OFF`) calls
  `board_sd_park()` before EN drops: `close_card()` unmounts and flushes and releases the card object,
  `sdmmc_host_deinit()` shuts the SDMMC host clock down, and CLK/CMD/D0–D3 are held low so the card-side
  pins do not leak while asleep. If the unmount fails the previous mount is kept and only the error is
  returned, without corrupting the probe state.
- On wake, `board_sd_restore()` restores the pin mode, clears `cached_info`/`media_invalidated`/`probe_state`/
  `cd_absent_reads` and re-probes the mount through `board_sd_start_probe()`; as `board_sd.h` already
  requires, every font, reader and upload handle must be closed before calling it.
- Only deep sleep is covered. Light sleep (`light_sleep_wait_until()`, `app_lock_sleep_wait()`) wakes on
  IOE, touch and accelerometer interrupts, so that path touches neither the SD card nor P05. On the deep
  sleep failure path `periph_resume()` runs before `board_sd_restore()`, so the card is not mounted while
  the IOE is still in its powered-down state.
- P05 (`IO_CAM_SCR`) is cut only for the whole-power cut (`board_ioe_sleep(true)`) and restored by
  `board_ioe_wake()` before it writes the port back; light sleep keeps the rail because it still carries
  an unverified load.
- Verification boundary: the cloud `idf.py --preview build` passes and 126 of the 129 host regression
  suites pass (`sleep_power` and `media` green); standby current and whether the TF card is readable after
  wake are not verified on hardware yet, so the saving is a code-reasoned direction.
- Rollback: deleting the two calls in `app_enter_host_sleep()` returns to the previous behaviour; the
  `board_sd_park/restore` pair does not change the existing mount semantics on its own.
## 9. 主机深睡唤醒源 / Host deep-sleep wake source

- EXT1 唤醒源就是 IOE 中断 GPIO2（`CONFIG_BOARD_IOE_INT_GPIO`），而加速度计 INT1 也接在同一根
  线与上（`BOARD_ACCEL_INT1` 同为 GPIO2），所以进睡前必须让这根线只由 TCA9555 的开漏输出与上拉
  决定，否则收到的低电平说不清是谁拉的。
- 深睡里数字 IO MUX 掉电，数字侧上拉整夜不生效；上拉改走 RTC IOMUX
  （`rtc_gpio_init` / `rtc_gpio_pulldown_dis` / `rtc_gpio_pullup_en`），EXT1 使能后由
  `RTC_PERIPH` 或 HOLD 保持该脚配置。切换之后必须用 `rtc_gpio_get_level()` 复核为高才继续。
- EXT1 改用 `esp_sleep_enable_ext1_wakeup_io()`；`esp_sleep_enable_ext1_wakeup()` 自 IDF v6.0
  起标记弃用。单脚掩码下 `ALL_LOW` 与 `ANY_LOW` 等价。
- `periph_suspend()` 已把加速度计 power down，但它停在推挽输出（`CTRL6=0x00`）；进睡前再调用
  `sc7a20h_int_route(acc, 0)` 把它放回开漏空载（`CTRL6=0x03`），按键拉低这根线时不会与它顶牛。
- 任何一步失败（GPIO2 不是 RTC IO、RTC 上拉失败、RTC pad 仍为低、EXT1 配不起来）都走
  `host_deep_sleep_fallback()`：还原 RTC 脚、恢复常开外设，交给调用方退回无期限锁屏浅睡，
  绝不进一个醒不来的深睡。
- 回退：把上拉换回 `gpio_config(pull_up_en)`、EXT1 换回 `esp_sleep_enable_ext1_wakeup()`，
  并删掉 `sc7a20h_int_route()` 那一行即可；其余不变。
- 仍未实测：深睡实测电流、短按唤醒成功率、「按住不放」与「连按两下」的时序。

- EXT1 watches the expander interrupt GPIO2 (`CONFIG_BOARD_IOE_INT_GPIO`), which is also where the
  accelerometer INT1 lands (`BOARD_ACCEL_INT1` is the same GPIO2), so before sleeping the line must be
  owned by the expander's open-drain output and the pull-up alone.
- The digital IO MUX loses power in deep sleep, so a digital pull-up does not survive the night; the
  pull-up moves to the RTC IOMUX (`rtc_gpio_init` / `rtc_gpio_pulldown_dis` / `rtc_gpio_pullup_en`),
  and arming EXT1 keeps that pad configuration through `RTC_PERIPH` or HOLD. After the switch the level
  must be re-read with `rtc_gpio_get_level()` and be high before going on.
- EXT1 now uses `esp_sleep_enable_ext1_wakeup_io()`; `esp_sleep_enable_ext1_wakeup()` is marked
  deprecated from IDF v6.0. With a one-pin mask `ALL_LOW` and `ANY_LOW` are equivalent.
- `periph_suspend()` already powers the accelerometer down, but it is left in push-pull
  (`CTRL6=0x00`); `sc7a20h_int_route(acc, 0)` returns it to open-drain idle (`CTRL6=0x03`) so a key
  pulling the line low does not fight it.
- Any failure (GPIO2 is not an RTC IO, the RTC pull-up fails, the RTC pad stays low, EXT1 cannot be
  armed) goes through `host_deep_sleep_fallback()`: restore the RTC pad and the always-on peripherals,
  and let the caller keep the untimed locked light sleep instead of entering a deep sleep that can
  never wake.
- Rollback: put the pull-up back on `gpio_config(pull_up_en)`, switch EXT1 back to
  `esp_sleep_enable_ext1_wakeup()` and drop the `sc7a20h_int_route()` call.
- Still unmeasured: deep-sleep current, short-press wake success rate, and the timing of a held press
  versus two quick presses.
