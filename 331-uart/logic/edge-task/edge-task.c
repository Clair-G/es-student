#include "edge-task.h"
#include "systime/systime.h"
//#include "platform/platform.h"


// пороги EMPTY_V 0.05f, RISE_V 2.0f, FULL_V 3.2f, FALL_V 1.3f, TIMEOUT_US 2000000
// состояние, режим линии, функция результата, начало фазы, время фронта вверх
#define EMPTY_V 0.05f
#define RISE_V 2.0f
#define FULL_V 3.2f
#define FALL_V 1.3f
#define TIMEOUT_US 2000000

typedef enum {
	IDLE,
	DISCHARGE,
	RISE,
	CHARGE,
	FALL,
} edge_task_state_t;

static edge_task_state_t edge_task_state;
static platform_line_mode_t platform_line_mode;
static edge_task_callback_t on_ready_cb;
static uint32_t rise_us;
static uint64_t started_us;


// enter(): уровень на линии через platform_line_set(), начало фазы — сейчас, новое состояние
static void enter(edge_task_state_t next_state)
{
	edge_task_state = next_state;
	started_us = systime_us();
}

// finish(): состояние IDLE, затем вызов функции результата
static void finish(bool ok, uint32_t fall_us)
{
	edge_task_state = IDLE;
	
	on_ready_cb(platform_line_mode, ok, ok ? rise_us : 0, fall_us);
}

// edge_task_start(): замер уже идёт — false; иначе запомнить режим и функцию,
// ноль на линии, состояние DISCHARGE
bool edge_task_start(platform_line_mode_t mode, edge_task_callback_t on_done)
{
	if (edge_task_state != IDLE || !on_done)
		return false;
	
	platform_line_mode = mode;
 	on_ready_cb = on_done;
	platform_line_set(platform_line_mode, false);
	enter(DISCHARGE);
	
	return true;
}

// edge_task_handle(): в IDLE ничего; иначе прошедшее время фазы и напряжение узла,
// переходы по таблице, фаза дольше TIMEOUT_US — finish(false, 0
void edge_task_handle(void)
{
	switch (edge_task_state)
	{
		case IDLE:
			break;
			
		case DISCHARGE:
		{
			if (systime_us() - started_us > TIMEOUT_US)
				finish(false, 0);
			else
				if (platform_voltage_read() < EMPTY_V)
				{
					platform_line_set(platform_line_mode, true);
				//	rise_us = systime_us();
					enter(RISE);
				}
			break;			
		}
		
		case RISE:
		{
			if (systime_us() - started_us > TIMEOUT_US)
				finish(false, 0);
			else
				if (platform_voltage_read() > RISE_V)
				{
					rise_us = systime_us() - started_us;
					enter(CHARGE);
				}
			break;			
		}
		
		case CHARGE:
		{
			if (systime_us() - started_us > TIMEOUT_US)
				finish(false, 0);
			else
				if (platform_voltage_read() > FULL_V)
				{
					platform_line_set(platform_line_mode, false);
					enter(FALL);
				}
			break;			
		}
		
		case FALL:
		{
			if (systime_us() - started_us > TIMEOUT_US)
				finish(false, 0);
			else
				if (platform_voltage_read() < FALL_V)
				{
					finish (true, systime_us() - started_us);
				
				}
			break;			
		}
	}
}