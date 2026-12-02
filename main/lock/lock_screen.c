/* SPDX-License-Identifier: Apache-2.0
 * 中文：独立锁屏输入循环；禁止触摸键、蓝牙、拿起或冷启动绕过密码。
 * English: Isolated locked-input loop; touch keys, BLE, pickup and cold starts cannot bypass authentication.
 * 用户修订：读取失败或确认未开启时直接返回；正常读取的已有密码必须摘要验证，模糊缓存与局部输入保持。
 * User revision: return for read failure or confirmed disabled state; require digest verification for readable enabled PINs, retaining cached frost and local input.
 */
#include "lock_screen.h"
#include "platform/s31_input.h"
#include "lock_pin.h"
#include "lock_calendar.h"
#include "lock_clock.h"
#include "settings.h"
#include "ui_pinpad.h"
#include "ui_kit.h"
#include "ui_builtin_image.h"
#include "sleep.h"
#include "boot_state.h"
#include "display.h"
#include "display_refresh.h"
#include "device_power.h"
#include "ble_page_turner.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#define FRAME_BYTES (684u*1216u/2u)
#ifndef LOCK_SCREEN_CACHE_PARENT
#define LOCK_SCREEN_CACHE_PARENT "/sdcard/.readpico"
#endif
#define LOCK_ART_PATH LOCK_SCREEN_CACHE_PARENT "/locks/pin-background.bin"
#define ART_MAGIC UINT32_C(0x50414432)
#define ART_MAGIC_RLE UINT32_C(0x50414433)
typedef struct {uint32_t magic,rotation,style,checksum;uint64_t wallpaper;} art_header_t;
static uint32_t checksum(const uint8_t *bytes){uint32_t h=2166136261u;for(unsigned i=0;i<FRAME_BYTES;++i)h=(h^bytes[i])*16777619u;return h;}
// 4bpp 帧的字节级 RLE：整字节游程、游程上限 255；压缩不划算时由调用方退回原始整帧。
// Byte-level RLE over the 4bpp frame: whole-byte runs capped at 255; the caller falls back to the raw frame when compression does not pay off.
static size_t rle_encode(const uint8_t *src,size_t src_len,uint8_t *dst,size_t dst_cap){
    size_t i=0,o=0;
    while(i<src_len){
        uint8_t v=src[i];size_t run=1;
        while(i+run<src_len&&src[i+run]==v&&run<255)++run;
        if(o+2>dst_cap)return 0;
        dst[o++]=(uint8_t)run;dst[o++]=v;i+=run;
    }
    return o;
}
static size_t rle_decode(const uint8_t *src,size_t src_len,uint8_t *dst,size_t dst_cap){
    size_t i=0,o=0;
    while(i+1<src_len){
        uint8_t run=src[i++];uint8_t v=src[i++];
        if(o+run>dst_cap)return 0;
        memset(dst+o,v,run);o+=run;
    }
    return o;
}
static uint64_t wallpaper_key(void){
    if(app_settings_lock_style()==4)return lock_calendar_key();
    // 背景选择参与缓存身份，切换后不能复用另一种背景。/ Include the ticket background in the cache identity.
    if(app_settings_lock_style()==0)return app_settings_ticket_background()==APP_TICKET_BACKGROUND_COVER
        ?UINT64_C(0x5449434b45543033):UINT64_C(0x5449434b45543032);
    if(app_settings_lock_style()!=1 && app_settings_lock_style()!=3)return 0;
    const char *path=app_settings_lock_style()==3?app_settings_bookmark_path():app_settings_wallpaper_path();
    uint64_t key=UINT64_C(14695981039346656037);
    for(const unsigned char *p=(const unsigned char*)path;*p;++p)key=(key^*p)*UINT64_C(1099511628211);
    struct stat st;
    if(stat(path,&st)==0){
        uint64_t info[2]={(uint64_t)st.st_size,(uint64_t)st.st_mtime};
        const unsigned char *bytes=(const unsigned char*)info;
        for(unsigned i=0;i<sizeof(info);++i)key=(key^bytes[i])*UINT64_C(1099511628211);
    }
    if (app_settings_lock_style() == 1) {
        uint8_t mode = (uint8_t)app_settings_wallpaper_mode();
        key = (key ^ mode) * UINT64_C(1099511628211);
    }
    return key;
}
bool lock_screen_restore(uint8_t *frame){
    if(!frame || app_settings_lock_style()==APP_LOCK_STYLE_CLOCK)return false;
    FILE *f=fopen(LOCK_ART_PATH,"rb");if(!f)return false;art_header_t h;
    // 跨样式/换壁纸后先拒绝旧图，再由锁屏入口绘制当前选择；不多分配一帧。
    // Reject old art before reading pixels after a style/wallpaper change; the lock entry draws the current choice without another frame.
    if(fread(&h,1,sizeof(h),f)!=sizeof(h)||(h.magic!=ART_MAGIC&&h.magic!=ART_MAGIC_RLE)||
       h.rotation!=(uint32_t)epd_get_rotation()||h.style!=app_settings_lock_style()||h.wallpaper!=wallpaper_key()){
        fclose(f);return false;
    }
    bool ok=false;
    if(h.magic==ART_MAGIC_RLE){
        // RLE 负载：4 字节长度 + 压缩数据；解码后按原帧校验。
        // RLE payload: a 4-byte length then the compressed data; verify against the original frame after decoding.
        uint32_t len32=0;
        uint8_t *rle=heap_caps_malloc(FRAME_BYTES,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(rle&&fread(&len32,1,sizeof(len32),f)==sizeof(len32)&&len32<=FRAME_BYTES&&
           fread(rle,1,len32,f)==len32&&fgetc(f)==EOF&&
           rle_decode(rle,len32,frame,FRAME_BYTES)==FRAME_BYTES){
            ok=h.checksum==checksum(frame);
        }
        if(rle)heap_caps_free(rle);
    }else{
        ok=fread(frame,1,FRAME_BYTES,f)==FRAME_BYTES&&fgetc(f)==EOF&&h.checksum==checksum(frame);
    }
    fclose(f);return ok;
}
bool lock_screen_save(const uint8_t *frame){
    if(!frame || app_settings_lock_style()==APP_LOCK_STYLE_CLOCK)return false;
    (void)mkdir(LOCK_SCREEN_CACHE_PARENT,0775);(void)mkdir(LOCK_SCREEN_CACHE_PARENT "/locks",0775);
    FILE *f=fopen(LOCK_ART_PATH ".tmp","wb");if(!f)return false;
    art_header_t h={.magic=ART_MAGIC,.rotation=(uint32_t)epd_get_rotation(),
        .style=app_settings_lock_style(),.checksum=checksum(frame),.wallpaper=app_settings_lock_style()==4?lock_calendar_frame_key():wallpaper_key()};
    // RLE 压缩：文字页多为长游程，压缩后远小于整帧；不划算时退回原始整帧（magic 保持 ART_MAGIC）。
    // RLE compress: text pages are long runs and compress far below the full frame; fall back to the raw frame (magic stays ART_MAGIC) when it does not pay off.
    uint8_t *rle=heap_caps_malloc(FRAME_BYTES,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    size_t rle_len=rle?rle_encode(frame,FRAME_BYTES,rle,FRAME_BYTES):0;
    bool use_rle=rle&&rle_len>0&&rle_len<FRAME_BYTES;
    if(use_rle)h.magic=ART_MAGIC_RLE;
    bool ok=fwrite(&h,1,sizeof(h),f)==sizeof(h);
    if(ok){
        if(use_rle){
            uint32_t len32=(uint32_t)rle_len;
            ok=fwrite(&len32,1,sizeof(len32),f)==sizeof(len32)&&fwrite(rle,1,rle_len,f)==rle_len&&fflush(f)==0;
        }else{
            ok=fwrite(frame,1,FRAME_BYTES,f)==FRAME_BYTES&&fflush(f)==0;
        }
    }
    if(fclose(f))ok=false;
    if(rle)heap_caps_free(rle);
    // FatFs 的 rename 遇到同名目标返回 FR_EXIST，不会覆盖：先删旧图再改名，否则换样式后缓存永远不更新。
    // FatFs rename returns FR_EXIST instead of overwriting: drop the old art first or the cache never updates after a style change.
    if(ok){(void)remove(LOCK_ART_PATH);ok=rename(LOCK_ART_PATH ".tmp",LOCK_ART_PATH)==0;}
    if(!ok)(void)remove(LOCK_ART_PATH ".tmp");
    return ok;
}
static void restore_art(uint8_t *fb,const uint8_t *original){
    if(app_settings_lock_style()==APP_LOCK_STYLE_CLOCK)(void)lock_clock_draw(fb);
    else if(original)memcpy(fb,original,FRAME_BYTES);
    else if(!lock_screen_restore(fb)){memset(fb,255,FRAME_BYTES);(void)ui_builtin_image_draw(fb,UI_BUILTIN_IMAGE_LOCK);}
}
static bool present(EpdiyHighlevelState *hl,EpdRect area){
    epd_poweron();enum EpdDrawError result=display_refresh_area(hl, DISPLAY_REFRESH_DETAIL, area, DISPLAY_REFRESH_DEFAULT);
    guard_draw_result(hl,result);
    // 灰阶差分失败只重建同一密码画面，绝不进入未验证的页面。
    // On a display failure rebuild this same protected screen, never an unauthenticated page.
    if(result!=EPD_DRAW_SUCCESS){result=update_display_full(hl);guard_draw_result(hl,result);}
    return result==EPD_DRAW_SUCCESS;
}
static void present_input(EpdiyHighlevelState *hl,EpdRect area){
    enum EpdDrawError result=display_refresh_area(hl, DISPLAY_REFRESH_FEEDBACK, area, DISPLAY_REFRESH_DEFAULT);
    guard_draw_result(hl,result);
    if(result!=EPD_DRAW_SUCCESS)present(hl,ui_pinpad_full());
}

void lock_screen_authenticate(EpdiyHighlevelState *hl,cst836u_handle_t touch,sc7a20h_handle_t acc,bool boot){
    if(!lock_pin_enabled())return;
    uint8_t *fb=epd_hl_get_framebuffer(hl);
    // 锁屏不是用户关蓝牙：保留自动重连目标，解锁后主循环起栈并连回。
    // Locking is not an explicit Bluetooth-off: keep the reconnect target so the main loop can
    // restart the stack and reconnect after unlock.
    (void)ble_pt_stop_for_sleep(2000);
    lock_screen_save(fb);
    const bool clock=app_settings_lock_style()==APP_LOCK_STYLE_CLOCK;
    uint8_t *original=!clock && heap_caps_get_free_size(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)>FRAME_BYTES+1024u*1024u
        ?heap_caps_malloc(FRAME_BYTES,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT):NULL;
    if(original)memcpy(original,fb,FRAME_BYTES);
    ui_pinpad_t pad={0};ui_pinpad_begin(&pad,fb,"输入密码");
    bool waiting=!boot;
    unsigned failures=0;int64_t retry_at=0;
    for(;;){
        if(waiting){
            restore_art(fb,original);bool painted=present(hl,ui_pinpad_full());
            if(clock)lock_clock_presented(painted);
            app_lock_wait_key_idle(800);epd_poweroff();
            // 定时关机失败回退原有锁屏等待及故障恢复；超时不能绕过密码验证。
            // A failed timed power-off falls back to existing locked wait/recovery; expiry cannot bypass PIN verification.
            app_lock_sleep_wait(hl,acc);
            // 浅睡期间日期可能变化；重建模糊底图，避免密码层恢复旧分钟。
            // Rebuild the frost from the current face after sleep instead of restoring an old minute.
            if(clock){(void)lock_clock_draw(fb);ui_pinpad_end(&pad);ui_pinpad_begin(&pad,fb,"输入密码");}
        }
        app_lock_wait_key_idle(800);
        ui_pinpad_reset(&pad,"输入密码","");
        if(esp_timer_get_time()/1000<retry_at){pad.blocked=true;snprintf(pad.notice,sizeof(pad.notice),"请等待 10 秒后重试");}
        // 直接推送完整密码画面一次，不再补刷第二段背景。/ Present the complete PIN screen once, without a second backdrop stage.
        ui_pinpad_paint(fb,&pad,ui_pinpad_full());present(hl,ui_pinpad_full());
        // 密码等待不是启动失败；待验证时保留一次性恢复，不提前开书。
        // Waiting for a PIN is not a failed boot; hold one-shot resume without opening the book.
        if(boot){pico_boot_ready();pico_boot_hold_resume();boot=false;}
        ui_gesture_t gesture={0};bool was_down=false,draining=true;
        app_touch_t latest={0};int64_t active_at=esp_timer_get_time()/1000,last_poll=active_at;
        bool cancel=false;
        while(!cancel){
            int64_t now=esp_timer_get_time()/1000;
            if(now-active_at>=30000){cancel=true;break;}
            if(now-last_poll>=40){last_poll=now;(void)device_power_poll();if(device_power_take_key_action()!=DEVICE_POWER_KEY_NONE){cancel=true;break;}}
            if(pad.blocked&&lock_pin_available()&&now>=retry_at){ui_pinpad_reset(&pad,NULL,"请重新输入");ui_pinpad_paint(fb,&pad,ui_pinpad_entry_area());present(hl,ui_pinpad_entry_area());}
            app_touch_t sample={0};esp_err_t error=s31_input_read_touch(touch,&sample);
            bool down=error==ESP_OK&&sample.touched;
            if(draining){if(!down&&error==ESP_OK)draining=false;was_down=down;vTaskDelay(pdMS_TO_TICKS(5));continue;}
            if(down)latest=sample;else{latest.touched=false;latest.count=0;}
            app_ctx_t ctx={.now_ms=now,.touch=&latest,.pressed=down&&!was_down,.released=!down&&was_down,.consumed=error!=ESP_OK};
            ui_gesture_event_t event;
            if(ui_gesture_feed(&gesture,&ctx,&event)){
                active_at=now;EpdRect dirty;ui_pin_result_t r=ui_pinpad_handle(&pad,&event,&dirty);
                if(r==UI_PIN_CANCEL){cancel=true;break;}
                if(r!=UI_PIN_NONE){ui_pinpad_paint_input(fb,&pad);present_input(hl,dirty);}
                if(r==UI_PIN_COMPLETE){
                    bool verified=lock_pin_verify(pad.digits);
                    if(verified){ui_pinpad_end(&pad);free(original);device_power_drain_events();ble_pt_event_t e;while(ble_pt_pop_key(&e)){}ble_pt_raw_t raw;while(ble_pt_pop_raw(&raw)){}return;}
                    ui_pinpad_reset(&pad,NULL,"密码不正确，请重试");
                    if(++failures>=3){failures=0;retry_at=now+10000;pad.blocked=true;snprintf(pad.notice,sizeof(pad.notice),"请等待 10 秒后重试");}
                    ui_pinpad_paint(fb,&pad,ui_pinpad_entry_area());present(hl,ui_pinpad_entry_area());
                }
            }
            was_down=down;vTaskDelay(pdMS_TO_TICKS(5));
        }
        ui_pinpad_reset(&pad,NULL,"");waiting=true;
    }
}
