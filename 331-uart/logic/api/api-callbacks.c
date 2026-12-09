#include "api-commands.h"

#include "firmware.h"

#include "led-task/led-task.h"
#include "button-task/button-task.h"
#include "pi-task/pi-task.h"
#include "edge-task/edge-task.h"
#include "uart-task/uart-task.h"
#include "block-task/block-task.h"

#include "profiling/profiling.h"
#include "systime/systime.h"
#include "device/device.h"
#include "logging/log.h"

#include <string.h>
#include <errno.h>
#include <ctype.h>

#define ECHO_MAX_LENGTH 32
#define BLOCK_SIZE 64

// осциллограмма команды scope: блок АЦП на 8,2 мс и текст, который
// помещается в него на самой медленной скорости
#define SCOPE_SAMPLES PLATFORM_BLOCK_MAX
#define SCOPE_BAUD_MIN 9600
#define SCOPE_TEXT_MAX 4

// строка команды text: ровно 32 символа, столько же мест в очереди приёма
static const char text_line[] = "0123456789ABCDEFGHIJKLMNOPQRSTUV";

static uint8_t block_data[BLOCK_SIZE];
static bool block_uses_irq;

static uint32_t scope_baud;
static uint8_t scope_rx[SCOPE_TEXT_MAX];
static size_t scope_rx_size;
static uint32_t scope_rx_errors;

static void cmd_info(const command_t *command);
static void cmd_uptime(const command_t *command);
static void cmd_profiling(const command_t *command);
static void cmd_profiling_reset(const command_t *command);
static void cmd_led_enable(const command_t *command);
static void cmd_led_disable(const command_t *command);
static void cmd_led_blink(const command_t *command);
static void cmd_led_period(const command_t *command);
static void cmd_button(const command_t *command);
static void cmd_pi_start(const command_t *command);
static void cmd_pi(const command_t *command);
static void cmd_edge(const command_t *command);
static void cmd_loop(const command_t *command);
static void cmd_echo(const command_t *command);
static void cmd_link(const command_t *command);
static void cmd_baud_shift(const command_t *command);
static void cmd_text(const command_t *command);
static void cmd_parity(const command_t *command);
static void cmd_block(const command_t *command);
static void cmd_scope(const command_t *command);

const api_command_t api_commands[] = {
    { "info", "device passport", cmd_info },
	{ "uptime", "time since reset", cmd_uptime },
	{ "led_enable", "led_enable", cmd_led_enable },
	{ "led_disable", "led_disable", cmd_led_disable },
	{ "led_blink", "led_blink", cmd_led_blink },
	{ "led_period", "led_period <period_ms>", cmd_led_period },
	{ "button", "button", cmd_button },
	{ "pi_start", "calculate pi: pi_start [<terms>]", cmd_pi_start },
	{ "pi", "returns pi: pi", cmd_pi },
	{ "profiling", "stopwatches", cmd_profiling },
	{ "profiling_reset", "reset stopwatches", cmd_profiling_reset },
	{ "edge", "rise and fall of the RC line: edge pp|od", cmd_edge },
	{ "loop", "UART0 loopback: loop internal|pins", cmd_loop },
	{ "echo", "text through UART0 and back: echo <text>", cmd_echo },
	{ "link", "text from UART0 to UART1 and back: link <text>", cmd_link },
	{ "baud_shift", "shift UART1 baud rate: baud_shift <percent>", cmd_baud_shift },
	{ "text", "32 characters from UART1 to UART0", cmd_text },
	{ "parity", "parity of UART0 and UART1: parity <rx> <tx>", cmd_parity },
	{ "block", "64 bytes from UART1 to UART0: block irq|poll", cmd_block },
	{ "scope", "UART0 line on ADC: scope <baud> <text>", cmd_scope },
};

const uint32_t api_command_count = sizeof(api_commands) / sizeof(api_commands[0]);

// Число без знака из десятичной записи. false — в записи не только цифры
// или число не помещается в uint32_t.
static bool parse_u32(const char *text, uint32_t *value)
{
    // strtoul приняла бы и знак: из "-1" получилось бы 4294967295
    if (!isdigit((unsigned char)text[0]))
    {
        return false;
    }

    char *end;
    errno = 0;
    unsigned long number = strtoul(text, &end, 10);

    // после числа остались символы или число не поместилось
    if (*end != '\0' || errno == ERANGE || number > UINT32_MAX)
    {
        return false;
    }

    *value = (uint32_t)number;
    return true;
}

// Число co знакjv из десятичной записи. false — в записи не только цифры
// или число не помещается в uint32_t.
static bool parse_32(const char *text, int32_t *value)
{
    char *end;
    errno = 0;
    long number = strtoul(text, &end, 10);

    // после числа остались символы или число не поместилось
    if (*end != '\0' || errno == ERANGE || number > INT32_MAX)
    {
        return false;
    }

    *value = (int32_t)number;
    return true;
}

static void print_led_state(void)
{
	led_state_t led_state = led_task_get_state();
	switch (led_state)
	{
		case LED_STATE_OFF:
		{
			printf("led: off, period %lu ms\n", led_task_get_period_ms());
			break;
		}
		case LED_STATE_ON:
		{
			printf("led: on, period %lu ms\n", led_task_get_period_ms());
			break;
		}
		case LED_STATE_BLINK:
		{
			printf("led: blink, period %lu ms\n", led_task_get_period_ms());
			break;
		}
	}
	
	return;
}

static void print_edge(platform_line_mode_t mode, bool ok, uint32_t rise_us, uint32_t fall_us)
{
	if (!ok)
	{	if (mode == PLATFORM_LINE_PUSH_PULL)
			printf("edge pp: timeout\n");
		else 
			printf("edge od: timeout\n");
	}
	else 
	{	if (mode == PLATFORM_LINE_PUSH_PULL)
			printf("edge pp: rise %.1f ms, fall %.1f ms\n", (float)rise_us/1000.0, (float)fall_us/1000.0);
		else 
			printf("edge od: rise %.1f ms, fall %.1f ms\n", (float)rise_us/1000.0, (float)fall_us/1000.0);
	}
}

static void cmd_info(const command_t *command)
{
    device_info_t info;
	device_get_info(&info);
	// печатаем паспорт устройства
	printf("name: %s\n", FIRMWARE_NAME);
	printf("version: %s\n", FIRMWARE_VERSION);
	// печатаем пять строк паспорта
	printf("project: %s\n", FIRMWARE_PROJECT);
    printf("repo: %s\n", FIRMWARE_REPO);
    printf("board: %s\n", info.board_type);//!
    printf("serial: %s\n", info.board_id);
    printf("chip: manufacturer 0x%03lx, part 0x%04lx, revision %lu\n", info.manufacturer, info.part, info.revision);
	printf("pico-sdk: %s\n", info.SDK_version);
}

static void cmd_uptime(const command_t *command)
{
	uint64_t uptime = systime_ms();
	printf("uptime: %llu ms\n", uptime);
}

static void cmd_pi_start(const command_t *command)
{
	uint32_t terms;
	if (command->argc == 0)
	{
		terms = pi_task_get_def_terms_num();
	}
	else
	{		
		if (command->argc > 1 || !parse_u32(command->argv[0], &terms))
		{
			printf("error: usage pi_start [terms]\n");
			return;
		}
		if (!terms)
		{
			printf("error: terms must be greater than 0\n");
			return;
		}
	}	 
	
	if (pi_task_start(terms))
		printf("pi: started, %ld terms\n", terms);
	else 
		printf("error: pi is busy\n");
   
}

static void cmd_pi(const command_t *command)
{	
	double result;
	uint32_t duration;
	if (pi_task_get_result(&result, &duration))
	{	
		printf("pi: %.9f in %lu ms\n", result, duration);
		return;
	}
	else if (!duration)
    {
        printf("pi: not started\n");
        return;
    }
	else 
		printf("pi: running\n");
   
}

static void cmd_profiling(const command_t *command)
{
	#if PROFILING_ENABLED
	uint32_t id = 0;
	profiling_result_t result;
	while (profiling_get(id, &result))
	{	
		printf("%s count %llu mean %.2f us max %lu us\n", 
				result.name, result.counts, result.mean, result.max);
		id++;
	}
	#else
	// профилирование выключено: вызовы ничего не делают
	printf("profiling is disabled in this build\n");
	#endif
}

static void cmd_profiling_reset(const command_t *command)
{
	profiling_reset();
	printf("profiling reset\n");
}

static void cmd_led_enable(const command_t *command)
{
	led_task_set_state(LED_STATE_ON);
	print_led_state();
}

static void cmd_led_disable(const command_t *command)
{
	led_task_set_state(LED_STATE_OFF);
	print_led_state();
}

static void cmd_led_blink(const command_t *command)
{
	led_task_set_state(LED_STATE_BLINK);
	print_led_state();
}

static void cmd_led_period(const command_t *command)
{
    uint32_t period_ms;

    if (command->argc != 1 || !parse_u32(command->argv[0], &period_ms))
    {
        printf("error: usage led_period <period_ms>\n");
        return;
    }

    // годится ли такой период, решает задача светодиода
    if (!led_task_set_period_ms(period_ms))
    {
        printf("error: period_ms must be greater than 0\n");
        return;
    }

    // ответ: состояние и период светодиода
	print_led_state();
}

static void cmd_button(const command_t *command)
{
	uint32_t id = 0;
	
	button_info_t info;
	while (button_task_get_info(id, &info))
	{	
		char *state; //max string length
		if (info.state) state = "pressed";
		else state = "released";
		
		printf("button %lu: %s, presses %llu\n", 
				(id + 1), state, info.presses);
		id++;
	}

	return;
}

static void cmd_edge(const command_t *command)
{
	if (command->argc == 1)
	{
		if (strcmp(command->argv[0], "pp") == 0)
		{
			if (!edge_task_start(PLATFORM_LINE_PUSH_PULL, print_edge))
				printf("error: edge is busy\n");
			return;
		}		
		if (strcmp(command->argv[0], "od") == 0)
		{	
			if (!edge_task_start(PLATFORM_LINE_OPEN_DRAIN, print_edge))
				printf("error: edge is busy\n");
			return;
		}
	}
	
	printf("error: usage edge pp|od\n");
	
}

// cmd_loop(): аргумент internal или pins, иначе error: usage loop internal|pins
// platform_uart_loop_set(), ответ loop: <аргумент>
static void cmd_loop(const command_t *command)
{
	    if (command->argc != 1)
    {
        puts("error: usage loop internal|pins\n");
        return;
    }
	
	const char *mode = command->argv[0];

    if (strcmp(mode, "internal") == 0)
    {
        platform_uart_loop_set(true);
    }
    else if (strcmp(mode, "pins") == 0)
    {
        platform_uart_loop_set(false);
    }
    else
    {
        puts("error: usage loop internal|pins\n");
        return;
    }

    printf("loop: %s\n", mode);
}

// print_bytes(): байты подряд, непечатные (isprint() == 0) — точкой
static void print_bytes(const uint8_t *data, size_t size)
{
    for (size_t i = 0; i < size; ++i)
    {
        putchar(isprint(data[i]) ? data[i] : '.');
    }
	
	
}

// print_errors(): err: none или err: и через пробел FE, PE, BE, OE по битам признаков
static void print_errors(uint32_t errors)
{
    printf("err:");

    if (errors == 0)
    {
        printf(" none");
        return;
    }

    if (errors & PLATFORM_UART_FE)
        printf(" FE");
    if (errors & PLATFORM_UART_PE)
        printf(" PE");
    if (errors & PLATFORM_UART_BE)
        printf(" BE");
    if (errors & PLATFORM_UART_OE)
        printf(" OE");
}


// print_echo(): rx: <принятое> <признаки>, например rx: ping err: none
static void print_echo(const uint8_t *data, size_t size, uint32_t errors)
{
	printf("rx: ");
    print_bytes(data, size);
    putchar(' ');
    print_errors(errors);
    putchar('\n');
}


// cmd_echo(): аргумент не один — error: usage echo <text>
// строка длиннее 32 символов — error: text longer than 32
// задача не приняла обмен — error: uart is busy
// иначе обмен UART0 → UART0 с функцией print_echo
static void cmd_echo(const command_t *command)
{
	if (command->argc != 1)
	{
		printf("error: usage echo <text>\n");
		return;
	}
	
	const char *data = command->argv[0];
    size_t size = strlen(data);
	
	if (size > ECHO_MAX_LENGTH)
	{
		printf("error: text longer than 32\n");
		return;
	}
	if (!uart_task_start(PLATFORM_UART0, PLATFORM_UART0, (const uint8_t *)data, size, print_echo))
		printf("error: uart is busy\n");
	
}

// print_link_back(): 1->0: <принятое> <признаки>
static void print_link_back(const uint8_t *data, size_t size, uint32_t errors)
{
    printf("1->0: ");
    print_bytes(data, size);
    putchar(' ');
    print_errors(errors);
    putchar('\n');
}

// print_link_forth(): 0->1: <принятое> <признаки>, затем обмен UART1 → UART0
// с принятыми байтами и функцией print_link_back
static void print_link_forth(const uint8_t *data, size_t size, uint32_t errors)
{
    printf("0->1: ");
    print_bytes(data, size);
    putchar(' ');
    print_errors(errors);
    putchar('\n');

    // с принятыми байтами UART1.
    if (!uart_task_start(PLATFORM_UART1, PLATFORM_UART0,
                         data, size, print_link_back))
    {
        printf("error: uart is busy\n");
    }
}

static void cmd_link(const command_t *command)
{
	if (command->argc != 1)
    {
        printf("error: usage link <text>\n");
        return;
    }
	
	const char *data = command->argv[0];
    size_t size = strlen(data);

    if (size > ECHO_MAX_LENGTH)
    {
        puts("error: text longer than 32\n");
        return;
    }

    if (!uart_task_start(PLATFORM_UART0, PLATFORM_UART1,
                         (const uint8_t *)data, size, print_link_forth))
    {
        printf("error: uart is busy\n");
    }
}

static void cmd_baud_shift(const command_t *command)
{
	int32_t percent;

    if (command->argc != 1 || !parse_32(command->argv[0], &percent))
    {
        printf("error: usage baud_shift <percent>\n");
        return;
    }
	if (percent < -50 || percent > 50)
	{
        printf("error: percent must be -50..50\n");
        return;
	}
    
	uint32_t uart1_baude_rate = 115200 * (100 + percent) / 100;
	printf("baud_shift: uart1 %lu baud\n", platform_uart_baud_set(PLATFORM_UART1, uart1_baude_rate));
}

static void print_text(const uint8_t *data, size_t size, uint32_t errors)
{
    printf("text: %u chars ", (unsigned int)size);
    print_bytes(data, size);
    putchar(' ');
    print_errors(errors);
    putchar('\n');
}

static void cmd_text(const command_t *command)
{
	if (command->argc != 0)
    {
        printf("error: usage text\n");
        return;
    }

    // 32 символа
    if (!uart_task_start(PLATFORM_UART1, PLATFORM_UART0,
        (const uint8_t *)text_line, sizeof(text_line) - 1, print_text))
    {
        printf("error: uart is busy\n");
    }
}

static bool parse_parity(const char *word, platform_parity_t *parity)
{
    if (strcmp(word, "none") == 0)
        *parity = PLATFORM_PARITY_NONE;
    else if (strcmp(word, "even") == 0)
        *parity = PLATFORM_PARITY_EVEN;
    else if (strcmp(word, "odd") == 0)
        *parity = PLATFORM_PARITY_ODD;
    else
        return false;

    return true;
}

static void cmd_parity(const command_t *command)
{
    platform_parity_t rx_parity;
    platform_parity_t tx_parity;

    if (command->argc != 2 ||
        !parse_parity(command->argv[0], &rx_parity) ||
        !parse_parity(command->argv[1], &tx_parity))
    {
        printf("error: usage parity none|even|odd none|even|odd\n");
        return;
    }

    platform_uart_parity_set(PLATFORM_UART0, rx_parity);
    platform_uart_parity_set(PLATFORM_UART1, tx_parity);

    printf("parity: uart0 %s, uart1 %s\n",
           command->argv[0], command->argv[1]);
}

static void print_block(const uint8_t *data, size_t size, uint32_t errors)
{
    platform_uart_rx_irq_set(false);

    // В poll ожидаем первые 32 байта. Сравниваем ровно принятый префикс.
    bool match = size > 0 && size <= sizeof(block_data) &&
                 memcmp(data, block_data, size) == 0;

    printf("block %s: %u/%u %s, ",
           block_uses_irq ? "irq" : "poll",
           (unsigned int)size,
           (unsigned int)sizeof(block_data),
           match ? "match" : "mismatch");

    print_errors(errors);
    putchar('\n');
}


static void cmd_block(const command_t *command)
{
    if (command->argc != 1)
    {
        printf("error: usage block irq|poll\n");
        return;
    }

    bool irq_on;
    if (strcmp(command->argv[0], "irq") == 0)
    {
        irq_on = true;
    }
    else if (strcmp(command->argv[0], "poll") == 0)
    {
        irq_on = false;
    }
    else
    {
        printf("error: usage block irq|poll\n");
        return;
    }

    for (size_t i = 0; i < sizeof(block_data); ++i)
    {
        block_data[i] = (uint8_t)i;
    }

    if (!uart_task_start(PLATFORM_UART1, PLATFORM_UART0,
                         block_data, sizeof(block_data), print_block))
    {
        printf("error: uart is busy\n");
        return;
    }

    block_uses_irq = irq_on;
    platform_uart_rx_irq_set(irq_on);
}

// print_scope_rx(): запомнить принятое UART1 и признаки ошибок
static void print_scope_rx(const uint8_t *data, size_t size, uint32_t errors)
{
    scope_rx_size = size < sizeof(scope_rx) ? size : sizeof(scope_rx);
    memcpy(scope_rx, data, scope_rx_size);
    scope_rx_errors = errors;
}

// print_scope(): вернуть обоим модулям 115 200 бит/с;
// scope: <отсчётов> samples, <частота> Hz, <скорость> baud, uart1 <принятое> <признаки>
// затем отсчёты по 16 в строке через пробел, последней строкой scope: end
static void print_scope(const uint16_t *samples, uint32_t count,
                        uint32_t time_us)
{
    //(void)time_us;
    platform_uart_baud_set(PLATFORM_UART0, 115200);
	platform_uart_baud_set(PLATFORM_UART1, 115200);

    printf("scope: %lu samples, %lu Hz, %lu baud, uart1 ",
           (unsigned long)count,
           (unsigned long)PLATFORM_SAMPLE_RATE_HZ,
           (unsigned long)scope_baud);
    print_bytes(scope_rx, scope_rx_size);
    putchar(' ');
    print_errors(scope_rx_errors);
    putchar('\n');

    for (uint32_t i = 0; i < count; ++i)
    {
        printf("%u", (unsigned int)samples[i]);
        putchar((i % 16 == 15 || i + 1 == count) ? '\n' : ' ');
    }

    printf("scope: end\n");
}

// cmd_scope(): два аргумента, скорость 9600..115200 и текст до четырёх символов,
// иначе error: usage scope <baud> <text>
// скорость обоим модулям, захват с функцией print_scope;
// захват не начат — вернуть 115 200 бит/с, error: adc busy;
// передача UART0 → UART1 с функцией print_scope_rx
static void cmd_scope(const command_t *command)
{
	uint32_t baud;
	
	if (command->argc != 2 || !parse_u32(command->argv[0], &baud) 
		|| baud < SCOPE_BAUD_MIN || baud > 115200)
    {
        printf("error: usage scope <baud> <text>\n");
        return;
    }
	
    const char *text = command->argv[1];
    size_t size = strlen(text);
    if (size == 0 || size > SCOPE_TEXT_MAX)
    {
        printf("error: usage scope <baud> <text>\n");
        return;
    }
	
	 if (platform_adc_busy())
    {
        printf("error: adc busy\n");
        return;
    }

    if (uart_task_busy())
    {
        printf("error: uart is busy\n");
        return;
    }
	
	scope_baud = baud;
    scope_rx_size = 0;
    scope_rx_errors = 0;
	platform_uart_baud_set(PLATFORM_UART0, baud);
    platform_uart_baud_set(PLATFORM_UART1, baud);
	
	if (!block_task_start(SCOPE_SAMPLES, print_scope))
    {
        platform_uart_baud_set(PLATFORM_UART0, 115200);
		platform_uart_baud_set(PLATFORM_UART1, 115200);
        printf("error: adc busy\n");
        return;
    }
	
	uart_task_start(PLATFORM_UART0, PLATFORM_UART1,
                    (const uint8_t *)text, size, print_scope_rx);
					
	
	

}