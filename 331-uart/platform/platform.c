#include "platform.h"

#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/adc.h"

static const uint STATE_BUTTON_PIN = 15;

#define ADC_PIN 26
#define ADC_CHANNEL 0

#define ADC_VREF_V 3.3f
#define ADC_LEVELS 4096

#define LINE_PIN 22

const platform_button_t buttons[] = {
    { STATE_BUTTON_PIN },
};

const uint32_t buttons_count = sizeof(buttons) / sizeof(buttons[0]);

static void buttons_init(void)
{
	for (int button_id = 0; button_id < buttons_count; button_id++)
	{
		gpio_init(buttons[button_id].pin);
		gpio_set_dir(buttons[button_id].pin, GPIO_IN);
		gpio_pull_up(buttons[button_id].pin);
	}
	
}

static void led_init(void)
{
	gpio_init(PICO_DEFAULT_LED_PIN);
	gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
	

}

// запускает стандартный ввод-вывод и настраивает выводы
void platform_init(void)
{
	stdio_init_all();
	buttons_init();
	led_init();
	
	adc_init();
	adc_gpio_init(ADC_PIN);

    gpio_init(LINE_PIN);
    platform_line_set(PLATFORM_LINE_PUSH_PULL, false);
}


void platform_led_set(bool on)
{
	gpio_put(PICO_DEFAULT_LED_PIN, on);
		
}

bool platform_led_get(void)
{
	return gpio_get(PICO_DEFAULT_LED_PIN);
		
}

// нажата ли кнопка сейчас, без подавления дребезга
bool platform_button_read(uint32_t button_id) //
{
	if (!gpio_get(buttons[button_id].pin)) 
		return true;
	
	return false;
}

float platform_voltage_read(void)
{
	adc_select_input(ADC_CHANNEL);
	
	return (float)adc_read() * ADC_VREF_V / ADC_LEVELS;
}

// вывод, который через резистор 1 кОм ведёт линию RC-цепи

void platform_line_set(platform_line_mode_t mode, bool high)
{
    if (mode == PLATFORM_LINE_PUSH_PULL)
    {
        // драйвер включён и сам задаёт уровень
        gpio_disable_pulls(LINE_PIN);
        gpio_put(LINE_PIN, high);
        gpio_set_dir(LINE_PIN, GPIO_OUT);
        return;
    }

    // открытый сток: в регистре выхода ноль, переключается только режим
    gpio_pull_up(LINE_PIN);
    gpio_put(LINE_PIN, 0);
    gpio_set_dir(LINE_PIN, high ? GPIO_IN : GPIO_OUT);
}