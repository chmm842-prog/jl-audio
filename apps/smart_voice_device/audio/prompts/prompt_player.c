#include "system/includes.h"
#include "server/audio_server.h"
#include "server/server_core.h"
#include "app_config.h"
#include "prompt_player.h"

#define PROMPT_DEC_BUF_LEN (12 * 1024)

struct prompt_player_context {
    struct server *dec_server;
    FILE *file;
};

static struct prompt_player_context prompt_ctx;
#define __this (&prompt_ctx)

static void prompt_player_release(void)
{
    if (__this->dec_server) {
        server_close(__this->dec_server);
        __this->dec_server = NULL;
    }
    if (__this->file) {
        fclose(__this->file);
        __this->file = NULL;
    }
}

static void prompt_player_event_handler(void *priv, int argc, int *argv)
{
    union audio_req req = {0};

    (void)priv;
    (void)argc;
    if (argv[0] != AUDIO_SERVER_EVENT_END &&
        argv[0] != AUDIO_SERVER_EVENT_ERR) {
        return;
    }

    if (__this->dec_server) {
        req.dec.cmd = AUDIO_DEC_STOP;
        server_request(__this->dec_server, AUDIO_REQ_DEC, &req);
    }
    prompt_player_release();
}

int prompt_player_play(const char *file_name)
{
    char path[128];
    union audio_req req = {0};
    int err;

    if (!file_name || !file_name[0]) {
        return -EINVAL;
    }
    if (__this->dec_server) {
        return -EBUSY;
    }

    snprintf(path, sizeof(path), "%s%s", CONFIG_VOICE_PROMPT_FILE_PATH,
             file_name);
    __this->file = fopen(path, "r");
    if (!__this->file) {
        return -ENOENT;
    }

    __this->dec_server = server_open("audio_server", "dec");
    if (!__this->dec_server) {
        prompt_player_release();
        return -EFAULT;
    }
    server_register_event_handler_to_task(__this->dec_server, NULL,
                                          prompt_player_event_handler,
                                          "app_core");

    req.dec.cmd = AUDIO_DEC_OPEN;
    req.dec.volume = CONFIG_AUDIO_DEFAULT_VOLUME;
    req.dec.output_buf_len = PROMPT_DEC_BUF_LEN;
    req.dec.file = __this->file;
    req.dec.priority = 1;
    req.dec.sample_source = CONFIG_AUDIO_DEC_PLAY_SOURCE;
    err = server_request(__this->dec_server, AUDIO_REQ_DEC, &req);
    if (err) {
        prompt_player_release();
        return err;
    }

    req.dec.cmd = AUDIO_DEC_START;
    err = server_request(__this->dec_server, AUDIO_REQ_DEC, &req);
    if (err) {
        prompt_player_release();
    }
    return err;
}

int prompt_player_stop(void)
{
    union audio_req req = {0};

    if (!__this->dec_server) {
        return 0;
    }
    req.dec.cmd = AUDIO_DEC_STOP;
    return server_request(__this->dec_server, AUDIO_REQ_DEC, &req);
}

int prompt_player_is_running(void)
{
    return __this->dec_server != NULL;
}
