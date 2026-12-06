#include "system/includes.h"
#include "asm/gpio.h"
#include "ph4_ph6_led_test.h"

#if PH4_PH6_LED_TEST_ENABLE

static u8 ph4_ph6_led_level;

static void ph4_ph6_led_test_toggle(void *priv)
{
    ph4_ph6_led_level = !ph4_ph6_led_level;
    gpio_direction_output(IO_PORTH_04, ph4_ph6_led_level);
    gpio_direction_output(IO_PORTH_06, !ph4_ph6_led_level);
}

#endif

void ph4_ph6_led_test_init(void)
{
#if PH4_PH6_LED_TEST_ENABLE
    ph4_ph6_led_test_toggle(NULL);
    sys_timer_add(NULL, ph4_ph6_led_test_toggle, 500);
#endif
}
