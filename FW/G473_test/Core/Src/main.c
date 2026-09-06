/* USER CODE BEGIN Header */
/**
 ******************************************************************************
 * @file           : main.c
 * @brief          : BAT ECU - Battery Monitoring & CAN Telemetry
 ******************************************************************************
 */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "adc.h"
#include "dma.h"
#include "fdcan.h"
#include "i2c.h"
#include "tim.h"
#include "usart.h"
#include "gpio.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "ina228.h"
#include <stdio.h>
#include <string.h>

#define TEST 0  // 0 = TX(정상 동작), 1 = RX(수신 테스트)
/* USER CODE END Includes */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* ── CAN ID ───────────────────────────────────────────── */
#define CAN_ID_BAT_STATUS       0x310

/* ── 주기 (ms) ────────────────────────────────────────── */
#define PERIOD_ADC_MS           10
#define PERIOD_CAN_TX_MS        100

/* ── 배터리 임계값 (10S Li-ion, 36V nominal) ──────────── */
#define BAT_VOLT_MAX            42.5    // [V] 과전압
#define BAT_VOLT_MIN            30.0    // [V] 저전압 (3.0V/cell)
#define BAT_CURR_MAX             20.0   // [A] 과전류
#define BAT_TEMP_MAX             60.0   // [°C] 과온
#define BAT_TEMP_MIN            -10.0   // [°C] 저온

/* ── 에러 비트 (내부 디버그용, CAN엔 0/1로만 나감) ────── */
#define ERR_NONE                0x00
#define ERR_OVER_VOLT           0x01
#define ERR_UNDER_VOLT          0x02
#define ERR_OVER_CURR           0x04
#define ERR_OVER_TEMP           0x08
#define ERR_UNDER_TEMP          0x10
#define ERR_INA228_FAIL         0x20

#define CLAMP(v, lo, hi)  ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))
/* USER CODE END PD */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* 0x310 : Battery Status (8 byte, big-endian)
 * [0:2] current  int16  0.001 A
 * [2:4] voltage  int16  0.1   V
 * [4]   temp     int8   1     °C
 * [5]   soc      int8   1     %
 * [6]   is_error int8   0=OK, 1=Error
 * [7]   seq      uint8  rollover counter
 */
typedef struct __attribute__((packed)) {
	uint8_t current_H;
	uint8_t current_L;
	uint8_t voltage_H;
	uint8_t voltage_L;
	int8_t  temp;
	int8_t  soc;
	int8_t  is_error;
	uint8_t seq;
} BatStatusPacket;
/* USER CODE END PTD */

/* Private variables ---------------------------------------------------------*/
/* USER CODE BEGIN PV */

/* ── ADC ──────────────────────────────────────────────── */
uint16_t adc_buf[2] = { 0, 0 };
uint16_t bat_raw    = 0;
uint16_t temp_raw   = 0;

/* ── 측정값 ───────────────────────────────────────────── */
double bat_adc  = 0.0;
double bat      = 0.0;   // [V] 배터리 전압
double temp_adc = 0.0;
double temp     = 0.0;   // [°C] 36V 파워라인 온도

static INA228_Data ina228;

/* ── 상태값 ───────────────────────────────────────────── */
int8_t  bat_soc_percent = 100;   // TODO: bms_soc 모듈 연결
uint8_t bat_err_bits    = ERR_NONE;  // 내부 상세 에러
int8_t  bat_error_flag  = 0;         // CAN 전송용 0/1

/* ── CAN ──────────────────────────────────────────────── */
BatStatusPacket can_tx_data;
uint8_t  can_rx_data[8];
FDCAN_RxHeaderTypeDef can_rx_header;

volatile uint32_t rx_count       = 0;
volatile uint8_t  rx_flag        = 0;
volatile uint32_t can_tx_fail_cnt = 0;
static   uint8_t  tx_seq         = 0;

/* ── 타이머 플래그 ────────────────────────────────────── */
volatile uint16_t tim1_ms_cnt = 0;
volatile uint16_t can_tx_cnt  = 0;
volatile uint8_t  adc_flag    = 0;
volatile uint8_t  can_tx_flag = 0;
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
/* USER CODE BEGIN PFP */
static void get_bat(void);
static void get_Temp(void);
static void CheckBatteryError(void);
static void BuildCANPayload(BatStatusPacket *pkt);
static HAL_StatusTypeDef SendCAN_Classic(uint32_t id, uint8_t *data);
static void CAN_FilterConfig(void);
/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* ── 1ms 타임베이스 ───────────────────────────────────── */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
	if (htim->Instance == TIM1) {
		tim1_ms_cnt++;
		can_tx_cnt++;

		if (tim1_ms_cnt >= PERIOD_ADC_MS) {
			adc_flag = 1;
			tim1_ms_cnt = 0;
		}
		if (can_tx_cnt >= PERIOD_CAN_TX_MS) {
			can_tx_flag = 1;
			can_tx_cnt = 0;
		}
	}
}

/* ── 배터리 전압 (82k / 4.99k 분압) ───────────────────── */
static void get_bat(void)
{
	bat_raw = adc_buf[1];
	bat_adc = (double)bat_raw * 0.000793;
	bat     = bat_adc * ((82.0 + 4.99) / 4.99);
}

/* ── NTC 온도 (3차 다항식 근사) ───────────────────────── */
static void get_Temp(void)
{
	temp_raw = adc_buf[0];
	temp_adc = (double)(temp_raw * 0.00087037) - 0.27;  // TODO: 오프셋 실측 튜닝
	temp = ((-15.08 * (temp_adc * temp_adc * temp_adc))
	      + ( 79.734 * (temp_adc * temp_adc))
	      - (169.71  *  temp_adc) + 188.34);
}

/* ── 에러 판정 ────────────────────────────────────────── */
static void CheckBatteryError(void)
{
	uint8_t err = ERR_NONE;

	if (bat  > BAT_VOLT_MAX)  err |= ERR_OVER_VOLT;
	if (bat  < BAT_VOLT_MIN)  err |= ERR_UNDER_VOLT;
	if (temp > BAT_TEMP_MAX)  err |= ERR_OVER_TEMP;
	if (temp < BAT_TEMP_MIN)  err |= ERR_UNDER_TEMP;

	if (ina228.current_A >  BAT_CURR_MAX ||
	    ina228.current_A < -BAT_CURR_MAX) err |= ERR_OVER_CURR;

	bat_err_bits   = err;
	bat_error_flag = (err != ERR_NONE) ? 1 : 0;
}

/* ── CAN 페이로드 생성 ────────────────────────────────── */
static void BuildCANPayload(BatStatusPacket *pkt)
{
	/* 전류 : A → mA (int16) */
	int32_t current_mA = (int32_t)(ina228.current_A * 1000.0f);
	current_mA = CLAMP(current_mA, -32000, 32000);
	pkt->current_H = (uint8_t)(((int16_t)current_mA >> 8) & 0xFF);
	pkt->current_L = (uint8_t)( (int16_t)current_mA       & 0xFF);

	/* 전압 : V → 0.1V (int16) */
	int32_t volt_dV = (int32_t)(bat * 10.0 + (bat >= 0 ? 0.5 : -0.5));
	volt_dV = CLAMP(volt_dV, -32000, 32000);
	pkt->voltage_H = (uint8_t)(((int16_t)volt_dV >> 8) & 0xFF);
	pkt->voltage_L = (uint8_t)( (int16_t)volt_dV       & 0xFF);

	/* 온도 : 반올림 후 int8 */
	int32_t t = (int32_t)(temp + (temp >= 0 ? 0.5 : -0.5));
	pkt->temp = (int8_t)CLAMP(t, -40, 125);

	/* SOC / Error / Seq */
	pkt->soc      = (int8_t)CLAMP(bat_soc_percent, 0, 100);
	pkt->is_error = bat_error_flag;
	pkt->seq      = tx_seq++;
}

/* ── CAN 송신 (Classic) ───────────────────────────────── */
static HAL_StatusTypeDef SendCAN_Classic(uint32_t id, uint8_t *data)
{
	FDCAN_TxHeaderTypeDef TxHeader;
	TxHeader.Identifier          = id;
	TxHeader.IdType              = FDCAN_STANDARD_ID;
	TxHeader.TxFrameType         = FDCAN_DATA_FRAME;
	TxHeader.DataLength          = FDCAN_DLC_BYTES_8;
	TxHeader.ErrorStateIndicator = FDCAN_ESI_ACTIVE;
	TxHeader.BitRateSwitch       = FDCAN_BRS_OFF;
	TxHeader.FDFormat            = FDCAN_CLASSIC_CAN;
	TxHeader.TxEventFifoControl  = FDCAN_NO_TX_EVENTS;
	TxHeader.MessageMarker       = 0;

	if (HAL_FDCAN_GetTxFifoFreeLevel(&hfdcan1) == 0) {
		can_tx_fail_cnt++;
		return HAL_BUSY;
	}

	HAL_StatusTypeDef st = HAL_FDCAN_AddMessageToTxFifoQ(&hfdcan1, &TxHeader, data);
	if (st != HAL_OK) can_tx_fail_cnt++;
	return st;
}

/* ── CAN 수신 콜백 ────────────────────────────────────── */
void HAL_FDCAN_RxFifo0Callback(FDCAN_HandleTypeDef *hfdcan, uint32_t RxFifo0ITs)
{
	if (RxFifo0ITs & FDCAN_IT_RX_FIFO0_NEW_MESSAGE) {
		HAL_FDCAN_GetRxMessage(hfdcan, FDCAN_RX_FIFO0, &can_rx_header, can_rx_data);
		rx_count++;
		rx_flag = 1;
	}
}

/* ── CAN 필터 (전체 통과) ─────────────────────────────── */
static void CAN_FilterConfig(void)
{
	FDCAN_FilterTypeDef sFilterConfig;
	sFilterConfig.IdType       = FDCAN_STANDARD_ID;
	sFilterConfig.FilterIndex  = 0;
	sFilterConfig.FilterType   = FDCAN_FILTER_MASK;
	sFilterConfig.FilterConfig = FDCAN_FILTER_TO_RXFIFO0;
	sFilterConfig.FilterID1    = 0x000;
	sFilterConfig.FilterID2    = 0x000;   // Mask 0 = 전체 통과
	HAL_FDCAN_ConfigFilter(&hfdcan1, &sFilterConfig);
}
/* USER CODE END 0 */

/**
 * @brief  The application entry point.
 */
int main(void)
{
	/* MCU Configuration------------------------------------------------------*/
	HAL_Init();
	SystemClock_Config();

	MX_GPIO_Init();
	MX_DMA_Init();
	MX_FDCAN1_Init();
	MX_USART2_UART_Init();
	MX_ADC1_Init();
	MX_I2C1_Init();
	MX_TIM1_Init();

	/* USER CODE BEGIN 2 */

	/* ── ADC 캘리브레이션 ── */
	if (HAL_ADCEx_Calibration_Start(&hadc1, ADC_SINGLE_ENDED) != HAL_OK) {
		Error_Handler();
	}

	/* ── INA228 초기화 ── */
	if (INA228_Init(&hi2c1) != INA228_OK) {
		Error_Handler();
	}
	INA228_ResetAccumulators();

	/* ── ADC DMA 시작 (Circular) ── */
	if (HAL_ADC_Start_DMA(&hadc1, (uint32_t*)adc_buf, 2) != HAL_OK) {
		Error_Handler();
	}

	/* ── CAN 시작 ── */
	CAN_FilterConfig();
	HAL_FDCAN_Start(&hfdcan1);
	HAL_FDCAN_ActivateNotification(&hfdcan1, FDCAN_IT_RX_FIFO0_NEW_MESSAGE, 0);

	/* ── 타임베이스 시작 (마지막) ── */
	HAL_TIM_Base_Start_IT(&htim1);

	/* USER CODE END 2 */

	/* Infinite loop */
	/* USER CODE BEGIN WHILE */
	while (1)
	{
		/* ── 10ms : 센싱 ── */
		if (adc_flag) {
			adc_flag = 0;

			get_bat();
			get_Temp();

			if (INA228_ReadAll(&ina228) != INA228_OK) {
				bat_err_bits |= ERR_INA228_FAIL;
				bat_error_flag = 1;
			}

			CheckBatteryError();
		}

#if TEST == 0
		/* ── 100ms : CAN 송신 ── */
		if (can_tx_flag) {
			can_tx_flag = 0;

			BuildCANPayload(&can_tx_data);
			SendCAN_Classic(CAN_ID_BAT_STATUS, (uint8_t*)&can_tx_data);

			HAL_GPIO_TogglePin(GPIOB, GPIO_PIN_12);
		}
#else
		/* ── RX 테스트 모드 ── */
		if (rx_flag) {
			rx_flag = 0;
			HAL_GPIO_TogglePin(GPIOB, GPIO_PIN_12);

			char uart_buf[80];
			int len = snprintf(uart_buf, sizeof(uart_buf),
				"RX[%lu] ID:%03lX  %02X %02X %02X %02X %02X %02X %02X %02X\r\n",
				rx_count, can_rx_header.Identifier,
				can_rx_data[0], can_rx_data[1], can_rx_data[2], can_rx_data[3],
				can_rx_data[4], can_rx_data[5], can_rx_data[6], can_rx_data[7]);
			HAL_UART_Transmit(&huart2, (uint8_t*)uart_buf, len, 100);
		}
#endif
		/* USER CODE END WHILE */
	}
	/* USER CODE END 3 */
}

/**
 * @brief System Clock Configuration
 */
void SystemClock_Config(void)
{
	RCC_OscInitTypeDef RCC_OscInitStruct = { 0 };
	RCC_ClkInitTypeDef RCC_ClkInitStruct = { 0 };

	HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1_BOOST);

	RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
	RCC_OscInitStruct.HSEState       = RCC_HSE_ON;
	RCC_OscInitStruct.PLL.PLLState   = RCC_PLL_ON;
	RCC_OscInitStruct.PLL.PLLSource  = RCC_PLLSOURCE_HSE;
	RCC_OscInitStruct.PLL.PLLM       = RCC_PLLM_DIV1;
	RCC_OscInitStruct.PLL.PLLN       = 21;
	RCC_OscInitStruct.PLL.PLLP       = RCC_PLLP_DIV2;
	RCC_OscInitStruct.PLL.PLLQ       = RCC_PLLQ_DIV2;
	RCC_OscInitStruct.PLL.PLLR       = RCC_PLLR_DIV2;
	if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK) {
		Error_Handler();
	}

	RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK
	                            | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
	RCC_ClkInitStruct.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
	RCC_ClkInitStruct.AHBCLKDivider  = RCC_SYSCLK_DIV1;
	RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
	RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

	if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK) {
		Error_Handler();
	}
}

/**
 * @brief  This function is executed in case of error occurrence.
 */
void Error_Handler(void)
{
	__disable_irq();
	while (1) {
	}
}

#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line)
{
}
#endif /* USE_FULL_ASSERT */
