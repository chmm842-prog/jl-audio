#include "app_config.h"
#include "voice_session.h"
#include "voice_session_internal.h"
#include "audio_capture.h"
#include "tts_player.h"
#include "system/timer.h"
#include "event/key_event.h"
#include "key/adkey.h"
#include "btstack/avctp_user.h"

#define LOG_TAG_CONST VOICE_SESSION
#define LOG_TAG "[VOICE_SESSION]"
#define LOG_ERROR_ENABLE
#define LOG_INFO_ENABLE
#include "debug.h"

/* Audio module log switches required by debug.h. */
const char log_tag_const_i_VOICE_SESSION AT(.LOG_TAG_CONST) = CONFIG_DEBUG_LIB(TRUE);
const char log_tag_const_e_VOICE_SESSION AT(.LOG_TAG_CONST) = CONFIG_DEBUG_LIB(TRUE);
const char log_tag_const_i_AUDIO_CAPTURE AT(.LOG_TAG_CONST) = CONFIG_DEBUG_LIB(TRUE);
const char log_tag_const_e_AUDIO_CAPTURE AT(.LOG_TAG_CONST) = CONFIG_DEBUG_LIB(TRUE);
const char log_tag_const_i_AUDIO_UPLINK AT(.LOG_TAG_CONST) = CONFIG_DEBUG_LIB(TRUE);
const char log_tag_const_e_AUDIO_UPLINK AT(.LOG_TAG_CONST) = CONFIG_DEBUG_LIB(TRUE);
const char log_tag_const_i_TTS_PLAYER AT(.LOG_TAG_CONST) = CONFIG_DEBUG_LIB(TRUE);
const char log_tag_const_e_TTS_PLAYER AT(.LOG_TAG_CONST) = CONFIG_DEBUG_LIB(TRUE);

#ifdef CONFIG_BT_ENABLE
#include "bt_manager.h"
#endif

struct voice_session_context voice_session_ctx = {0};
#define __this (&voice_session_ctx)

int voice_session_trigger_start(u8 trigger);
int voice_session_trigger_stop(u8 trigger);
static int voice_session_trigger_start_internal(u8 trigger, u8 continuous_followup);
static void voice_session_continuous_exit(const char *reason);
static void voice_session_bt_focus_reply_wait_stop(void);
static void voice_session_bt_focus_guard_stop(void);
static int voice_session_bt_focus_guard_start(void);
static void voice_session_bt_focus_hold_for_reply(void);
static void voice_session_bt_focus_release_to_tts(void);
static void voice_session_continuous_start_timer_stop(void);
static void voice_session_continuous_reply_timer_stop(void);
static int voice_session_continuous_start_timer_start(void);
static void voice_session_wakeup_start_delay_stop(void);
static int voice_session_capture_start_now(u8 trigger, u8 continuous_followup, u8 focus_ready);
__attribute__((weak)) void aisp_suspend(void)
{
}

__attribute__((weak)) void aisp_resume(void)
{
}

static void voice_session_aisp_hold_acquire(void)
{
    if (__this->aisp_held)
    {
        return;
    }

    aisp_suspend();
    __this->aisp_held = 1;
    log_info("[AISP_FOCUS] suspend");
}

static void voice_session_aisp_hold_release(const char *reason)
{
    if (!__this->aisp_held)
    {
        return;
    }

    __this->aisp_held = 0;
    log_info("[AISP_FOCUS] resume: %s", reason ? reason : "-");
    aisp_resume();
}

static void voice_session_wakeup_start_delay_stop(void)
{
    if (__this->wakeup_start_delay_timer_id)
    {
        sys_timeout_del(__this->wakeup_start_delay_timer_id);
        __this->wakeup_start_delay_timer_id = 0;
    }
    __this->wakeup_start_pending = 0;
}

static void voice_session_bt_focus_guard_stop(void)
{
    if (__this->bt_focus_guard_timer_id)
    {
        sys_timeout_del(__this->bt_focus_guard_timer_id);
        __this->bt_focus_guard_timer_id = 0;
    }
}

static void voice_session_bt_focus_guard_timeout(void *priv)
{
    (void)priv;
    __this->bt_focus_guard_timer_id = 0;

#ifdef CONFIG_BT_ENABLE
    if (!__this->bt_focus_held)
    {
        return;
    }

    /*
     * A phone may restart A2DP while TTS is still draining. Reassert the
     * already-supported pause/mute operations until the complete voice
     * transaction releases focus. This prevents a late SBC decoder start
     * from overlapping the Opus TTS decoder lifecycle.
     */
    bt_music_local_mute_set(1);
    bt_music_ai_pause();

    if (voice_session_bt_focus_guard_start())
    {
        log_error("[BT_FOCUS] guard reschedule fail");
    }
#endif
}

static int voice_session_bt_focus_guard_start(void)
{
#ifdef CONFIG_BT_ENABLE
    voice_session_bt_focus_guard_stop();
    if (!__this->bt_focus_held)
    {
        return 0;
    }

    __this->bt_focus_guard_timer_id = sys_timeout_add_to_task(
            "app_core", NULL,
            voice_session_bt_focus_guard_timeout,
            VOICE_BT_FOCUS_GUARD_MS);
    if (!__this->bt_focus_guard_timer_id)
    {
        log_error("[BT_FOCUS] guard timer add fail");
        return -1;
    }
#endif
    return 0;
}

static void voice_session_bt_focus_duck_for_record(u8 trigger)
{
#ifdef CONFIG_BT_ENABLE
    voice_session_bt_focus_reply_wait_stop();
    if (__this->bt_focus_held)
    {
        log_info("[BT_FOCUS] keep bt music muted for next record");
        __this->bt_focus_wait_reply = 0;
        if (!__this->bt_focus_guard_timer_id)
        {
            voice_session_bt_focus_guard_start();
        }
        return;
    }

    log_info("[BT_FOCUS] record mute bt music");
    __this->bt_focus_held = 1;
    __this->bt_focus_wait_reply = 0;
    bt_music_local_mute_set(1);

    if (trigger == VOICE_TRIGGER_WAKEUP)
    {
        bt_music_ai_pause();
    }

    if (voice_session_bt_focus_guard_start())
    {
        log_error("[BT_FOCUS] continue without guard");
    }
#endif
}

static void voice_session_bt_focus_restore(void)
{
#ifdef CONFIG_BT_ENABLE
    voice_session_bt_focus_reply_wait_stop();
    if (!__this->bt_focus_held && !__this->bt_focus_wait_reply)
    {
        return;
    }
    log_info("[BT_FOCUS] record restore bt music");
    voice_session_bt_focus_guard_stop();
    __this->bt_focus_held = 0;
    __this->bt_focus_wait_reply = 0;
    bt_music_local_mute_set(0);
    bt_music_ai_resume();
#endif
}

static void voice_session_bt_focus_reply_wait_stop(void)
{
    if (__this->bt_focus_reply_wait_timer_id)
    {
        sys_timeout_del(__this->bt_focus_reply_wait_timer_id);
        __this->bt_focus_reply_wait_timer_id = 0;
    }
}

static void voice_session_bt_focus_reply_wait_timeout(void *priv)
{
    (void)priv;

    __this->bt_focus_reply_wait_timer_id = 0;
    if (!__this->bt_focus_wait_reply)
    {
        return;
    }

    if (__this->continuous_active)
    {
        voice_session_continuous_exit("reply timeout");
        return;
    }

    log_info("[BT_FOCUS] reply wait timeout restore bt music");
    voice_session_bt_focus_restore();
    voice_session_aisp_hold_release("reply timeout");
}

static void voice_session_bt_focus_hold_for_reply(void)
{
#ifdef CONFIG_BT_ENABLE
    if (!__this->bt_focus_held)
    {
        return;
    }

    voice_session_bt_focus_reply_wait_stop();
    __this->bt_focus_wait_reply = 1;
    if (__this->continuous_active)
    {
        log_info("[BT_FOCUS] continuous reply wait uses session timeout");
        return;
    }

    __this->bt_focus_reply_wait_timer_id = sys_timeout_add_to_task("app_core", NULL,
            voice_session_bt_focus_reply_wait_timeout,
            VOICE_BT_REPLY_WAIT_MS);
    if (!__this->bt_focus_reply_wait_timer_id)
    {
        log_error("[BT_FOCUS] reply wait timer add fail");
        voice_session_bt_focus_restore();
    }
#endif
}

static void voice_session_bt_focus_release_to_tts(void)
{
#ifdef CONFIG_BT_ENABLE
    if (!__this->bt_focus_wait_reply && !__this->bt_focus_held)
    {
        return;
    }

    voice_session_bt_focus_reply_wait_stop();
    __this->bt_focus_wait_reply = 0;
    log_info("[BT_FOCUS] reply start keep bt music muted");
#endif
}

void voice_session_on_tts_stop(void)
{
    if (__this->continuous_active)
    {
        voice_session_continuous_reply_timer_stop();
        __this->continuous_wait_reply = 0;
        if (voice_session_continuous_start_timer_start())
        {
            voice_session_continuous_exit("next record timer fail");
        }
        return;
    }

    voice_session_bt_focus_restore();
    voice_session_aisp_hold_release("tts stop");
}

static void voice_session_continuous_start_timer_stop(void)
{
    if (__this->continuous_start_timer_id)
    {
        sys_timeout_del(__this->continuous_start_timer_id);
        __this->continuous_start_timer_id = 0;
    }
}

static void voice_session_continuous_reply_timer_stop(void)
{
    if (__this->continuous_reply_timer_id)
    {
        sys_timeout_del(__this->continuous_reply_timer_id);
        __this->continuous_reply_timer_id = 0;
    }
}

static void voice_session_continuous_exit(const char *reason)
{
    voice_session_continuous_start_timer_stop();
    voice_session_continuous_reply_timer_stop();
    __this->continuous_active = 0;
    __this->continuous_followup = 0;
    __this->continuous_wait_reply = 0;
    log_info("[CONTINUOUS] exit: %s", reason ? reason : "-");
    voice_session_bt_focus_restore();
    voice_session_aisp_hold_release(reason ? reason : "continuous exit");
}

static void voice_session_continuous_reply_timeout(void *priv)
{
    (void)priv;

    __this->continuous_reply_timer_id = 0;
    if (!__this->continuous_active || !__this->continuous_wait_reply)
    {
        return;
    }

    voice_session_continuous_exit("server reply timeout");
}

static int voice_session_continuous_reply_timer_start(void)
{
    voice_session_continuous_reply_timer_stop();
    __this->continuous_reply_timer_id = sys_timeout_add_to_task(
            "app_core", NULL,
            voice_session_continuous_reply_timeout,
            VOICE_CONTINUOUS_REPLY_TIMEOUT_MS);
    if (!__this->continuous_reply_timer_id)
    {
        log_error("[CONTINUOUS] reply timeout add fail");
        return -1;
    }
    return 0;
}

static void voice_session_continuous_start_timeout(void *priv)
{
    int err;

    (void)priv;
    __this->continuous_start_timer_id = 0;
    if (!__this->continuous_active)
    {
        return;
    }

    log_info("[CONTINUOUS] follow-up record start");
    err = voice_session_trigger_start_internal(VOICE_TRIGGER_WAKEUP, 1);
    if (err)
    {
        voice_session_continuous_exit("follow-up start fail");
    }
}

static int voice_session_continuous_start_timer_start(void)
{
    voice_session_continuous_start_timer_stop();
    __this->continuous_start_timer_id = sys_timeout_add_to_task(
            "app_core", NULL,
            voice_session_continuous_start_timeout,
            VOICE_CONTINUOUS_RESTART_DELAY_MS);
    if (!__this->continuous_start_timer_id)
    {
        log_error("[CONTINUOUS] next record timer add fail");
        return -1;
    }

    log_info("[CONTINUOUS] next record in %d ms",
             VOICE_CONTINUOUS_RESTART_DELAY_MS);
    return 0;
}

const char *voice_session_trigger_name(u8 trigger)
{
    switch (trigger)
    {
    case VOICE_TRIGGER_KEY:
        return "key";
    case VOICE_TRIGGER_WAKEUP:
        return "wakeup";
    default:
        return "none";
    }
}

static void voice_session_clear_wakeup_timeout(void)
{
    if (__this->wakeup_timeout_id)
    {
        sys_timeout_del(__this->wakeup_timeout_id);
        __this->wakeup_timeout_id = 0;
    }
}

static void voice_session_clear_server_response_timeout(void)
{
    if (__this->server_response_timeout_id)
    {
        sys_timeout_del(__this->server_response_timeout_id);
        __this->server_response_timeout_id = 0;
    }
}

void voice_session_reset_trigger_state(void)
{
    voice_session_clear_wakeup_timeout();
    voice_session_clear_server_response_timeout();
    __this->trigger = VOICE_TRIGGER_NONE;
    __this->vad_enabled = 0;
    __this->speak_started = 0;
}

static void voice_session_wakeup_timeout(void *priv)
{
    (void)priv;

    __this->wakeup_timeout_id = 0;
    if (__this->trigger != VOICE_TRIGGER_WAKEUP)
    {
        return;
    }

    if (__this->streaming)
    {
        log_info("wakeup record timeout: %d ms", VOICE_WAKEUP_MAX_RECORD_MS);
        voice_session_trigger_stop(VOICE_TRIGGER_WAKEUP);
    }
}

static int voice_session_start_wakeup_timeout(void)
{
    voice_session_clear_wakeup_timeout();
    __this->wakeup_timeout_id = sys_timeout_add_to_task("app_core", NULL,
                                voice_session_wakeup_timeout,
                                VOICE_WAKEUP_MAX_RECORD_MS);
    if (!__this->wakeup_timeout_id)
    {
        log_error("wakeup timeout add fail");
        return -1;
    }
    return 0;
}

static void voice_session_server_response_stop(void *priv)
{
    (void)priv;

    __this->server_response_timeout_id = 0;
    if (__this->trigger != VOICE_TRIGGER_WAKEUP)
    {
        return;
    }

    if (__this->streaming)
    {
        log_info("server response stop wakeup record");
        voice_session_trigger_stop(VOICE_TRIGGER_WAKEUP);
    }
}

void voice_session_on_server_response(void)
{
    if (__this->continuous_active && __this->continuous_wait_reply)
    {
        voice_session_continuous_reply_timer_stop();
        __this->continuous_wait_reply = 0;
        log_info("[CONTINUOUS] server response received");
    }

    if (__this->trigger != VOICE_TRIGGER_WAKEUP)
    {
        return;
    }

    if (!__this->streaming)
    {
        return;
    }

    if (__this->server_response_timeout_id)
    {
        return;
    }

    __this->server_response_timeout_id = sys_timeout_add_to_task("app_core", NULL,
                                           voice_session_server_response_stop,
                                           1);
    if (!__this->server_response_timeout_id)
    {
        log_error("server response stop add fail");
    }
}

void voice_session_on_tts_start(void)
{
    if (__this->aisp_held)
    {
        log_info("[AISP_FOCUS] keep suspended during tts");
    }
    voice_session_bt_focus_release_to_tts();
}

static int voice_session_capture_start_now(u8 trigger, u8 continuous_followup, u8 focus_ready)
{
    u8 use_vad = trigger == VOICE_TRIGGER_WAKEUP;
    int err;

    if (!focus_ready)
    {
        if (trigger == VOICE_TRIGGER_WAKEUP && !__this->aisp_held)
        {
            voice_session_aisp_hold_acquire();
        }
        voice_session_bt_focus_duck_for_record(trigger);
    }

    err = audio_capture_stream_start(trigger, use_vad);
    if (err)
    {
        if (trigger == VOICE_TRIGGER_WAKEUP && !continuous_followup)
        {
            voice_session_aisp_hold_release("record start fail");
        }
        voice_session_bt_focus_restore();
        return -1;
    }

    if (trigger == VOICE_TRIGGER_WAKEUP)
    {
        log_info("[WAKEUP] 唤醒成功, 录音开始 (followup=%d)", continuous_followup);
    }

    if (trigger == VOICE_TRIGGER_WAKEUP &&
        voice_session_start_wakeup_timeout())
    {
        voice_session_trigger_stop(trigger);
        voice_session_continuous_exit("record timeout add fail");
        return -1;
    }

    if (trigger == VOICE_TRIGGER_WAKEUP)
    {
        if (!continuous_followup)
        {
            __this->continuous_active = 1;
            log_info("[CONTINUOUS] armed after wakeup");
        }
        __this->continuous_followup = continuous_followup ? 1 : 0;
        __this->continuous_wait_reply = 0;
    }

    return 0;
}

static void voice_session_wakeup_start_delay_timeout(void *priv)
{
    int err;

    (void)priv;
    __this->wakeup_start_delay_timer_id = 0;
    if (!__this->wakeup_start_pending)
    {
        return;
    }
    __this->wakeup_start_pending = 0;

    if (!__this->aisp_held ||
        __this->streaming || __this->enc_server ||
        tts_player_is_running() ||
        __this->uplink_running || __this->uplink_pid)
    {
        log_error("[BT_FOCUS] delayed record state invalid: aisp=%d stream=%d enc=%p tts=%d uplink=%d/%d",
                  __this->aisp_held,
                  __this->streaming,
                  __this->enc_server,
                  tts_player_is_running(),
                  __this->uplink_running,
                  __this->uplink_pid);
        voice_session_bt_focus_restore();
        voice_session_aisp_hold_release("delayed record invalid");
        return;
    }

    log_info("[BT_FOCUS] A2DP settle done, start record");
    err = voice_session_capture_start_now(VOICE_TRIGGER_WAKEUP, 0, 1);
    if (err)
    {
        log_error("[BT_FOCUS] delayed record start fail");
    }
}

static int voice_session_trigger_start_internal(u8 trigger, u8 continuous_followup)
{
    if (trigger != VOICE_TRIGGER_KEY &&
        trigger != VOICE_TRIGGER_WAKEUP)
    {
        return -1;
    }

    if (__this->wakeup_start_pending)
    {
        if (trigger == VOICE_TRIGGER_WAKEUP)
        {
            return 0;
        }
        log_error("record busy: wakeup start pending");
        return -1;
    }

    if (__this->streaming || __this->enc_server)
    {
        if (__this->trigger == trigger)
        {
            return 0;
        }
        log_error("record busy: active=%s, request=%s",
                  voice_session_trigger_name(__this->trigger),
                  voice_session_trigger_name(trigger));
        return -1;
    }

    if (trigger == VOICE_TRIGGER_WAKEUP &&
        (tts_player_is_running() ||
         (!continuous_followup && __this->aisp_held) ||
         __this->uplink_running || __this->uplink_pid))
    {
        log_info("ignore wakeup: tts/downlink/uplink busy");
        return -1;
    }

    if (continuous_followup &&
        (!__this->continuous_active || !__this->aisp_held))
    {
        log_error("[CONTINUOUS] invalid follow-up state: active=%d aisp=%d",
                  __this->continuous_active, __this->aisp_held);
        return -1;
    }

    /*
     * A2DP pause/local-mute is asynchronous. For the first wakeup turn,
     * suspend KWS, request BT pause/mute, then wait briefly before opening
     * the Opus encoder. Continuous follow-up turns are already muted.
     */
    if (trigger == VOICE_TRIGGER_WAKEUP &&
        !continuous_followup &&
        VOICE_BT_WAKE_SETTLE_MS)
    {
        voice_session_aisp_hold_acquire();
        voice_session_bt_focus_duck_for_record(trigger);
        __this->wakeup_start_pending = 1;
        __this->wakeup_start_delay_timer_id = sys_timeout_add_to_task(
                "app_core", NULL,
                voice_session_wakeup_start_delay_timeout,
                VOICE_BT_WAKE_SETTLE_MS);
        if (!__this->wakeup_start_delay_timer_id)
        {
            __this->wakeup_start_pending = 0;
            log_error("[BT_FOCUS] A2DP settle timer add fail");
            voice_session_bt_focus_restore();
            voice_session_aisp_hold_release("settle timer fail");
            return -1;
        }
        log_info("[BT_FOCUS] wait A2DP settle: %d ms",
                 VOICE_BT_WAKE_SETTLE_MS);
        return 0;
    }

    return voice_session_capture_start_now(trigger, continuous_followup, 0);
}

int voice_session_trigger_start(u8 trigger)
{
    return voice_session_trigger_start_internal(trigger, 0);
}

int voice_session_trigger_stop(u8 trigger)
{
    u8 active_trigger = __this->trigger;
    u8 had_speech = __this->speak_started;
    u8 was_followup = __this->continuous_followup;
    int err;

    if (trigger != VOICE_TRIGGER_KEY &&
        trigger != VOICE_TRIGGER_WAKEUP)
    {
        return -1;
    }

    if (trigger == VOICE_TRIGGER_WAKEUP && __this->wakeup_start_pending)
    {
        voice_session_wakeup_start_delay_stop();
        voice_session_bt_focus_restore();
        voice_session_aisp_hold_release("wakeup start cancelled");
        return 0;
    }

    if (!__this->streaming && !__this->enc_server)
    {
        if (trigger == VOICE_TRIGGER_WAKEUP)
        {
            voice_session_continuous_exit("record inactive");
        }
        else
        {
            voice_session_bt_focus_restore();
        }
        return 0;
    }

    if (active_trigger != trigger)
    {
        log_error("stop trigger mismatch: active=%s, request=%s",
                  voice_session_trigger_name(active_trigger),
                  voice_session_trigger_name(trigger));
        if (trigger == VOICE_TRIGGER_WAKEUP)
        {
            voice_session_continuous_exit("trigger mismatch");
        }
        return -1;
    }

    err = audio_capture_stream_stop();
    __this->continuous_followup = 0;

    if (!err)
    {
        if (active_trigger == VOICE_TRIGGER_WAKEUP)
        {
            if (__this->continuous_active && !had_speech)
            {
                log_info("[CONTINUOUS] no speech%s, return to wakeup",
                         was_followup ? " in follow-up" : "");
                voice_session_continuous_exit("no speech");
                return 0;
            }

            log_info("[AISP_FOCUS] keep suspended waiting reply");
            if (__this->continuous_active)
            {
                __this->continuous_wait_reply = 1;
                if (voice_session_continuous_reply_timer_start())
                {
                    voice_session_continuous_exit("reply timer fail");
                    return -1;
                }
            }
        }
        voice_session_bt_focus_hold_for_reply();
    }
    else
    {
        if (active_trigger == VOICE_TRIGGER_WAKEUP)
        {
            voice_session_continuous_exit("record stop err");
        }
        else
        {
            voice_session_bt_focus_restore();
        }
    }

    return err;
}

int voice_session_wakeup_start(void)
{
    return voice_session_trigger_start(VOICE_TRIGGER_WAKEUP);
}

int voice_session_wakeup_stop(void)
{
    return voice_session_trigger_stop(VOICE_TRIGGER_WAKEUP);
}

static void voice_session_record_key_scan(void *priv)
{
#if TCFG_ADKEY_ENABLE
    u8 raw_key;
    u8 old_key;

    raw_key = ad_get_key_value();
    if (raw_key != __this->report_key)
    {
        log_info("adkey raw change: %d -> %d",
                 __this->report_key, raw_key);
        __this->report_key = raw_key;
    }

    if (raw_key == __this->last_raw_key)
    {
        if (__this->stable_count < VOICE_KEY_STABLE_COUNT)
        {
            __this->stable_count++;
        }
    }
    else
    {
        __this->last_raw_key = raw_key;
        __this->stable_count = 1;
    }

    if (__this->stable_count < VOICE_KEY_STABLE_COUNT ||
        raw_key == __this->stable_key)
    {
        return;
    }

    old_key = __this->stable_key;
    __this->stable_key = raw_key;
    log_info("adkey stable change: %d -> %d", old_key, raw_key);

    if (old_key != VOICE_RECORD_KEY && raw_key == VOICE_RECORD_KEY)
    {
        voice_session_trigger_start(VOICE_TRIGGER_KEY);
    }
    else if (old_key == VOICE_RECORD_KEY && raw_key != VOICE_RECORD_KEY)
    {
        voice_session_trigger_stop(VOICE_TRIGGER_KEY);
    }
#endif
}

int voice_session_init(void)
{
#if !TCFG_ADKEY_ENABLE
    log_error("ADKEY disabled, key record test unavailable");
    return -1;
#else
    if (__this->key_timer_id)   //防止建立多个定时器
    {
        return 0;
    }

    __this->last_raw_key = NO_KEY;
    __this->stable_key = NO_KEY;
    __this->stable_count = 0;
    __this->report_key = NO_KEY;

    __this->key_timer_id = sys_timer_add(NULL, voice_session_record_key_scan, VOICE_KEY_SCAN_MS);
    if (!__this->key_timer_id)
    {
        log_error("key scan timer add fail");
        return -1;
    }

    log_info("key record init: hold key=%d to talk, release to stop",
             VOICE_RECORD_KEY);
    log_info("[BT_FOCUS] wake settle=%dms, guard=%dms",
             VOICE_BT_WAKE_SETTLE_MS,
             VOICE_BT_FOCUS_GUARD_MS);
    return 0;
#endif
}

void voice_session_deinit(void)
{
    voice_session_wakeup_start_delay_stop();
    voice_session_bt_focus_guard_stop();
    voice_session_continuous_start_timer_stop();
    voice_session_continuous_reply_timer_stop();
    __this->continuous_active = 0;
    __this->continuous_followup = 0;
    __this->continuous_wait_reply = 0;

    if (__this->key_timer_id)
    {
        sys_timer_del(__this->key_timer_id);
        __this->key_timer_id = 0;
    }
    if (__this->trigger == VOICE_TRIGGER_KEY ||
        __this->trigger == VOICE_TRIGGER_WAKEUP)
    {
        voice_session_trigger_stop(__this->trigger);
    }
    else
    {
        audio_capture_stream_stop();
    }
}

void voice_session_dump_status(void)
{
    log_info("mode: key => press-to-talk, wakeup => vad stop + timeout");
    log_info("record key: %d", VOICE_RECORD_KEY);
    log_info("sample rate: %d Hz", VOICE_SAMPLE_RATE);
    log_info("record channel: %d, bit width: 16bit", VOICE_RECORD_CHANNEL);
    log_info("adc gain: %d", VOICE_ADC_GAIN);
    log_info("ws opus: bitrate=%d, frame=%dms",
             VOICE_OPUS_BITRATE, VOICE_OPUS_FRAME_MS);
    log_info("wakeup vad: start=%dms, stop=%dms, max=%dms",
             VOICE_VAD_START_THRESHOLD_MS,
             VOICE_VAD_STOP_THRESHOLD_MS,
             VOICE_WAKEUP_MAX_RECORD_MS);
    log_info("active trigger: %s, vad=%d, speak=%d",
             voice_session_trigger_name(__this->trigger),
             __this->vad_enabled,
             __this->speak_started);
    log_info("streaming: %s", __this->streaming ? "Yes" : "No");
    log_info("bt wake: settle=%dms pending=%d focus=%d guard=%d/%dms",
             VOICE_BT_WAKE_SETTLE_MS,
             __this->wakeup_start_pending,
             __this->bt_focus_held,
             __this->bt_focus_guard_timer_id,
             VOICE_BT_FOCUS_GUARD_MS);
    log_info("continuous: active=%d followup=%d wait_reply=%d restart=%dms reply_timeout=%dms",
             __this->continuous_active,
             __this->continuous_followup,
             __this->continuous_wait_reply,
             VOICE_CONTINUOUS_RESTART_DELAY_MS,
             VOICE_CONTINUOUS_REPLY_TIMEOUT_MS);
}
