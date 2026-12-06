#include "system/app_core.h"
#include "system/includes.h"
#include "app_config.h"
#include "bt_manager.h"

/* Generic Wi-Fi/provisioning handling remains in app_main.c. */
extern void app_default_event_handler(struct sys_event *event);

static int product_app_event_handler(struct application *app,
                                     struct sys_event *event)
{
    (void)app;

#ifdef CONFIG_BT_ENABLE
    if (event->type == SYS_BT_EVENT) {
        int handled = bt_event_handler(event);
        if (handled) {
            return handled;
        }
    }
#endif

    app_default_event_handler(event);
    return false;
}

static int product_app_state_machine(struct application *app,
                                     enum app_state state,
                                     struct intent *it)
{
    (void)app;
    (void)state;
    (void)it;
    return 0;
}

static const struct application_operation product_app_ops = {
    .state_machine = product_app_state_machine,
    .event_handler = product_app_event_handler,
};

REGISTER_APPLICATION(product_app) = {
    .name = "product_app",
    .ops = &product_app_ops,
    .state = APP_STA_DESTROY,
};
