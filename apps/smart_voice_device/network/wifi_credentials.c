#include "app_config.h"
#include "system/includes.h"
#include "wifi/wifi_connect.h"
#include "syscfg/syscfg_id.h"
#include "asm/crc16.h"
#include "wifi_credentials.h"

#ifdef CONFIG_NET_ENABLE

#define WIFI_CREDENTIALS_PROFILE_A_ID  VM_USER_ID_INDEX
#define WIFI_CREDENTIALS_PROFILE_B_ID  (VM_USER_ID_INDEX - 3)
#define WIFI_CREDENTIALS_PROFILE_MAGIC 0x57424c45
#define WIFI_CREDENTIALS_PROFILE_VERSION 1

struct wifi_saved_profile {
    u32 magic;
    u32 seq;
    u8 version;
    u8 valid;
    u8 ssid_len;
    u8 pwd_len;
    u8 security;
    u8 reserved[3];
    char ssid[WIFI_SSID_MAX_LEN + 1];
    char pwd[WIFI_PWD_MAX_LEN + 1];
    u8 reserved_tail;
    u16 crc;
};

#define WIFI_CREDENTIALS_PROFILE_CRC_LEN ((u32)&(((struct wifi_saved_profile *)0)->crc))

static int wifi_credentials_seq_newer(u32 lhs, u32 rhs)
{
    return (s32)(lhs - rhs) > 0;
}

static int wifi_credentials_load_one(u16 id, struct wifi_saved_profile *profile)
{
    u16 crc;
    int ret;

    memset(profile, 0, sizeof(*profile));
    ret = syscfg_read(id, profile, sizeof(*profile));
    crc = CRC16(profile, WIFI_CREDENTIALS_PROFILE_CRC_LEN);
    printf("[WIFI_LOAD] vm_read idx=%d ret=%d magic=0x%x seq=%d ver=%d valid=%d ssid_len=%d pwd_len=%d crc_ok=%d\n",
           id,
           ret,
           profile->magic,
           profile->seq,
           profile->version,
           profile->valid,
           profile->ssid_len,
           profile->pwd_len,
           (ret == sizeof(*profile) && crc == profile->crc));

    if (ret != sizeof(*profile) ||
        profile->magic != WIFI_CREDENTIALS_PROFILE_MAGIC ||
        profile->version != WIFI_CREDENTIALS_PROFILE_VERSION ||
        !profile->valid ||
        profile->ssid_len == 0 ||
        profile->ssid_len > WIFI_SSID_MAX_LEN ||
        profile->pwd_len > WIFI_PWD_MAX_LEN ||
        crc != profile->crc) {
        return -1;
    }

    profile->ssid[profile->ssid_len] = '\0';
    profile->pwd[profile->pwd_len] = '\0';
    return 0;
}

int wifi_credentials_read(char *ssid, int ssid_len, char *pwd, int pwd_len)
{
    struct wifi_saved_profile profile_a;
    struct wifi_saved_profile profile_b;
    struct wifi_saved_profile *profile = NULL;
    int ret_a;
    int ret_b;

    if (!ssid || ssid_len <= WIFI_SSID_MAX_LEN || !pwd || pwd_len <= WIFI_PWD_MAX_LEN) {
        return -1;
    }

    ret_a = wifi_credentials_load_one(WIFI_CREDENTIALS_PROFILE_A_ID, &profile_a);
    ret_b = wifi_credentials_load_one(WIFI_CREDENTIALS_PROFILE_B_ID, &profile_b);

    if (!ret_a && (ret_b || profile_a.seq == profile_b.seq ||
                   wifi_credentials_seq_newer(profile_a.seq, profile_b.seq))) {
        profile = &profile_a;
    } else if (!ret_b) {
        profile = &profile_b;
    } else {
        puts("[WIFI_LOAD] no valid saved ble wifi\n");
        return -1;
    }

    if (profile->ssid_len >= ssid_len || profile->pwd_len >= pwd_len) {
        printf("[WIFI_LOAD] output buffer too small ssid_len=%d,pwd_len=%d\n",
               profile->ssid_len, profile->pwd_len);
        return -1;
    }
    memset(ssid, 0, ssid_len);
    memset(pwd, 0, pwd_len);
    memcpy(ssid, profile->ssid, profile->ssid_len);
    memcpy(pwd, profile->pwd, profile->pwd_len);
    printf("[WIFI_LOAD] selected idx=%d seq=%d ssid_len=%d pwd_len=%d\n",
           profile == &profile_a ? WIFI_CREDENTIALS_PROFILE_A_ID : WIFI_CREDENTIALS_PROFILE_B_ID,
           profile->seq, profile->ssid_len, profile->pwd_len);
    return 0;
}

static int wifi_credentials_write_profile(const char *ssid, u32 ssid_len, const char *pwd, u32 pwd_len)
{
    struct wifi_saved_profile profile;
    struct wifi_saved_profile profile_a;
    struct wifi_saved_profile profile_b;
    struct wifi_saved_profile verify;
    u32 seq;
    u16 id;
    u16 verify_crc;
    int valid_a;
    int valid_b;
    int ret;

    if (!ssid || !ssid_len) {
        puts("[WIFI_SAVE] skip empty ssid\n");
        return -1;
    }

    if (ssid_len > WIFI_SSID_MAX_LEN || pwd_len > WIFI_PWD_MAX_LEN ||
        (pwd_len && (!pwd || pwd_len < 8))) {
        printf("[WIFI_SAVE] invalid len ssid_len=%d,pwd_len=%d\n", ssid_len, pwd_len);
        return -1;
    }

    valid_a = !wifi_credentials_load_one(WIFI_CREDENTIALS_PROFILE_A_ID, &profile_a);
    valid_b = !wifi_credentials_load_one(WIFI_CREDENTIALS_PROFILE_B_ID, &profile_b);

    if (!valid_a) {
        id = WIFI_CREDENTIALS_PROFILE_A_ID;
        seq = valid_b ? profile_b.seq + 1 : 1;
    } else if (!valid_b) {
        id = WIFI_CREDENTIALS_PROFILE_B_ID;
        seq = profile_a.seq + 1;
    } else if (wifi_credentials_seq_newer(profile_a.seq, profile_b.seq)) {
        id = WIFI_CREDENTIALS_PROFILE_B_ID;
        seq = profile_a.seq + 1;
    } else {
        id = WIFI_CREDENTIALS_PROFILE_A_ID;
        seq = profile_b.seq + 1;
    }

    memset(&profile, 0, sizeof(profile));
    profile.magic = WIFI_CREDENTIALS_PROFILE_MAGIC;
    profile.seq = seq;
    profile.version = WIFI_CREDENTIALS_PROFILE_VERSION;
    profile.valid = 1;
    profile.ssid_len = ssid_len;
    profile.pwd_len = pwd_len;
    memcpy(profile.ssid, ssid, ssid_len);
    if (pwd_len) {
        memcpy(profile.pwd, pwd, pwd_len);
    }
    profile.crc = CRC16(&profile, WIFI_CREDENTIALS_PROFILE_CRC_LEN);

    printf("[WIFI_SAVE] begin target_idx=%d seq=%d ssid_len=%d pwd_len=%d\n",
           id, profile.seq, profile.ssid_len, profile.pwd_len);
    ret = syscfg_write(id, &profile, sizeof(profile));
    printf("[WIFI_SAVE] write ret=%d\n", ret);
    if (ret != sizeof(profile)) {
        return -1;
    }

    memset(&verify, 0, sizeof(verify));
    ret = syscfg_read(id, &verify, sizeof(verify));
    printf("[WIFI_SAVE] readback ret=%d\n", ret);
    verify_crc = CRC16(&verify, WIFI_CREDENTIALS_PROFILE_CRC_LEN);
    printf("[WIFI_SAVE] verify magic=0x%x ver=%d valid=%d crc_ok=%d\n",
           verify.magic, verify.version, verify.valid,
           ret == sizeof(verify) && verify_crc == verify.crc);
    if (ret != sizeof(verify) ||
        verify.magic != WIFI_CREDENTIALS_PROFILE_MAGIC ||
        verify.version != WIFI_CREDENTIALS_PROFILE_VERSION ||
        !verify.valid || verify.ssid_len != profile.ssid_len ||
        verify.pwd_len != profile.pwd_len || verify_crc != verify.crc ||
        memcmp(verify.ssid, profile.ssid, profile.ssid_len) ||
        memcmp(verify.pwd, profile.pwd, profile.pwd_len)) {
        return -1;
    }

    printf("[WIFI_SAVE] committed idx=%d seq=%d\n", id, verify.seq);
    return 0;
}

int wifi_credentials_save(const char *ssid, u32 ssid_len, const char *pwd, u32 pwd_len)
{
    int sdk_ret;
    int profile_ret;

    if (!ssid || !ssid_len) {
        return -1;
    }

    profile_ret = wifi_credentials_write_profile(ssid, ssid_len, pwd, pwd_len);
    if (profile_ret) {
        return -1;
    }
    sdk_ret = wifi_store_mode_info(STA_MODE, (char *)ssid, (char *)(pwd ? pwd : ""));
    printf("[WIFI_SAVE] sdk_store ret=%d ssid_len=%d pwd_len=%d\n",
           sdk_ret, ssid_len, pwd_len);
    return sdk_ret >= 0 ? 0 : -1;
}

int wifi_credentials_clear(void)
{
    struct wifi_saved_profile empty;
    struct wifi_saved_profile verify_a;
    struct wifi_saved_profile verify_b;
    struct wifi_mode_info info;
    char ssid[WIFI_SSID_MAX_LEN + 1] = {0};
    char pwd[WIFI_PWD_MAX_LEN + 1] = {0};
    int have_ssid = 0;
    int sdk_ret = 0;
    int ret_a;
    int ret_b;
    int read_a;
    int read_b;

    if (!wifi_credentials_read(ssid, sizeof(ssid), pwd, sizeof(pwd))) {
        have_ssid = 1;
    } else {
        memset(&info, 0, sizeof(info));
        info.mode = STA_MODE;
        if (!wifi_get_mode_stored_info(&info) && info.ssid && info.ssid[0] &&
            strlen(info.ssid) <= WIFI_SSID_MAX_LEN) {
            strcpy(ssid, info.ssid);
            have_ssid = 1;
        }
    }

    memset(&empty, 0, sizeof(empty));
    ret_a = syscfg_write(WIFI_CREDENTIALS_PROFILE_A_ID, &empty, sizeof(empty));
    ret_b = syscfg_write(WIFI_CREDENTIALS_PROFILE_B_ID, &empty, sizeof(empty));
    printf("[WIFI_SAVE] clear idx=%d ret=%d idx=%d ret=%d\n",
           WIFI_CREDENTIALS_PROFILE_A_ID, ret_a,
           WIFI_CREDENTIALS_PROFILE_B_ID, ret_b);

    memset(&verify_a, 0xff, sizeof(verify_a));
    memset(&verify_b, 0xff, sizeof(verify_b));
    read_a = syscfg_read(WIFI_CREDENTIALS_PROFILE_A_ID, &verify_a, sizeof(verify_a));
    read_b = syscfg_read(WIFI_CREDENTIALS_PROFILE_B_ID, &verify_b, sizeof(verify_b));
    printf("[WIFI_SAVE] clear verify idx=%d ret=%d zero=%d idx=%d ret=%d zero=%d\n",
           WIFI_CREDENTIALS_PROFILE_A_ID, read_a,
           read_a == sizeof(verify_a) && !memcmp(&verify_a, &empty, sizeof(empty)),
           WIFI_CREDENTIALS_PROFILE_B_ID, read_b,
           read_b == sizeof(verify_b) && !memcmp(&verify_b, &empty, sizeof(empty)));
    if (have_ssid) {
        sdk_ret = wifi_del_stored_sta_info(ssid);
        printf("[WIFI_SAVE] clear sdk_store ret=%d ssid_len=%d\n",
               sdk_ret, strlen(ssid));
    }
    memset(pwd, 0, sizeof(pwd));

    return (ret_a == sizeof(empty) && ret_b == sizeof(empty) &&
            read_a == sizeof(verify_a) && read_b == sizeof(verify_b) &&
            !memcmp(&verify_a, &empty, sizeof(empty)) &&
            !memcmp(&verify_b, &empty, sizeof(empty)) && sdk_ret >= 0) ? 0 : -1;
}

#endif
