/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "usb_device.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "usbd_cdc_if.h"

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
ADC_HandleTypeDef hadc1;

UART_HandleTypeDef huart1;

/* USER CODE BEGIN PV */
#define VREF        3.3f
#define ADC_MAX     4095.0f
#define R_FIXED     10000.0f
#define R0          10000.0f
#define T0          298.15f
#define BETA        3976.0f

#define NTC_COUNT           9
#define RAW_SAMPLES         5
#define SCAN_INTERVAL_MS    10

/* Penyimpanan 5 raw samples untuk 9 NTC */
float raw_temperature_samples[NTC_COUNT][RAW_SAMPLES];

/* Hasil averaging 5 samples untuk 9 NTC */
float average_temperature[NTC_COUNT];

/* Penanda siklus pengukuran */
uint32_t measurement_cycle = 0;

char uart_buffer[1024];
volatile uint8_t usb_status = 255;

volatile uint32_t adc_ntc1 = 0;
volatile uint32_t adc_ntc2 = 0;
volatile uint32_t adc_ntc3 = 0;
volatile uint32_t adc_ntc4 = 0;
volatile uint32_t adc_ntc5 = 0;
volatile uint32_t adc_ntc6 = 0;
volatile uint32_t adc_ntc7 = 0;
volatile uint32_t adc_ntc8 = 0;
volatile uint32_t adc_ntc9 = 0;

volatile float temperature_ntc1 = 0.0f;
volatile float temperature_ntc2 = 0.0f;
volatile float temperature_ntc3 = 0.0f;
volatile float temperature_ntc4 = 0.0f;
volatile float temperature_ntc5 = 0.0f;
volatile float temperature_ntc6 = 0.0f;
volatile float temperature_ntc7 = 0.0f;
volatile float temperature_ntc8 = 0.0f;
volatile float temperature_ntc9 = 0.0f;

extern volatile uint8_t cdc_recording_command;

volatile uint8_t recording_active = 0;

uint32_t last_sample_tick = 0;
uint32_t led_tick = 0;

uint8_t led_phase = 0;

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_ADC1_Init(void);
static void MX_USART1_UART_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

float Read_NTC_Temperature(uint32_t channel)
{
    ADC_ChannelConfTypeDef sConfig = {0};

    uint32_t adc_value;
    float voltage;
    float resistance;
    float temperature_kelvin;
    float temperature_celsius;

    sConfig.Channel = channel;
    sConfig.Rank = 1;
    sConfig.SamplingTime = ADC_SAMPLETIME_84CYCLES;

    if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK)
    {
        return -999.0f;
    }

    if (HAL_ADC_Start(&hadc1) != HAL_OK)
    {
        return -999.0f;
    }

    if (HAL_ADC_PollForConversion(&hadc1, 10) != HAL_OK)
    {
        HAL_ADC_Stop(&hadc1);
        return -999.0f;
    }

    adc_value = HAL_ADC_GetValue(&hadc1);
    HAL_ADC_Stop(&hadc1);

    if (adc_value == 0 || adc_value >= 4095)
    {
        return -999.0f;
    }

    voltage = ((float)adc_value / ADC_MAX) * VREF;

    resistance = R_FIXED * (VREF / voltage - 1.0f);

    if (resistance <= 0.0f)
    {
        return -999.0f;
    }

    temperature_kelvin =
        1.0f / ((1.0f / T0) +
        (logf(resistance / R0) / BETA));

    temperature_celsius = temperature_kelvin - 273.15f;

    return temperature_celsius;
}


void Process_USB_Command(void)
{
    uint8_t command = cdc_recording_command;

    if (command == 0)
    {
        return;
    }

    cdc_recording_command = 0;

    if (command == 1)
    {
        recording_active = 1;
    }
    else if (command == 2)
    {
        recording_active = 0;
    }
}

void Update_Record_LED(void)
{
    uint32_t current_tick = HAL_GetTick();

    /* LED menyala terus saat recording */
    if (recording_active)
    {
        HAL_GPIO_WritePin(
            LED_record_GPIO_Port,
            LED_record_Pin,
            GPIO_PIN_SET
        );

        led_phase = 0;
        led_tick = current_tick;

        return;
    }

    /* Double blink saat standby */
    switch (led_phase)
    {
        case 0:
            HAL_GPIO_WritePin(
                LED_record_GPIO_Port,
                LED_record_Pin,
                GPIO_PIN_SET
            );

            if (current_tick - led_tick >= 80)
            {
                led_phase = 1;
                led_tick = current_tick;
            }
            break;

        case 1:
            HAL_GPIO_WritePin(
                LED_record_GPIO_Port,
                LED_record_Pin,
                GPIO_PIN_RESET
            );

            if (current_tick - led_tick >= 150)
            {
                led_phase = 2;
                led_tick = current_tick;
            }
            break;

        case 2:
            HAL_GPIO_WritePin(
                LED_record_GPIO_Port,
                LED_record_Pin,
                GPIO_PIN_SET
            );

            if (current_tick - led_tick >= 150)
            {
                led_phase = 3;
                led_tick = current_tick;
            }
            break;

        case 3:
            HAL_GPIO_WritePin(
                LED_record_GPIO_Port,
                LED_record_Pin,
                GPIO_PIN_RESET
            );

            if (current_tick - led_tick >= 1550)
            {
                led_phase = 0;
                led_tick = current_tick;
            }
            break;
    }
}

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_ADC1_Init();
  MX_USART1_UART_Init();
  MX_USB_DEVICE_Init();
  /* USER CODE BEGIN 2 */

  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
      
     /* Proses perintah USB CDC */
    Process_USB_Command();

    /* Update LED indikator PA8 */
    Update_Record_LED();

    /* ==========================================
      KONFIGURASI 9 SENSOR NTC
      ========================================== */

    uint32_t adc_channels[NTC_COUNT] = {
        ADC_CHANNEL_0,
        ADC_CHANNEL_1,
        ADC_CHANNEL_2,
        ADC_CHANNEL_3,
        ADC_CHANNEL_4,
        ADC_CHANNEL_5,
        ADC_CHANNEL_6,
        ADC_CHANNEL_7,
        ADC_CHANNEL_8
    };

    volatile float *temperatures[NTC_COUNT] = {
        &temperature_ntc1,
        &temperature_ntc2,
        &temperature_ntc3,
        &temperature_ntc4,
        &temperature_ntc5,
        &temperature_ntc6,
        &temperature_ntc7,
        &temperature_ntc8,
        &temperature_ntc9
    };

    /* ==========================================
      TAHAP 1: AMBIL 5 RAW SAMPLES
      Satu scan mencakup seluruh 9 NTC
      ========================================== */

    uint32_t next_scan_tick = HAL_GetTick();

    for (uint8_t sample = 0; sample < RAW_SAMPLES; sample++)
    {
        /* Tunggu sampai jadwal scan berikutnya */
        if (sample > 0)
        {
            next_scan_tick += SCAN_INTERVAL_MS;

            while ((int32_t)(HAL_GetTick() - next_scan_tick) < 0)
            {
                Process_USB_Command();
                Update_Record_LED();
            }
        }

        /* Baca seluruh 9 sensor */
        for (uint8_t sensor = 0; sensor < NTC_COUNT; sensor++)
        {
            raw_temperature_samples[sensor][sample] =
                Read_NTC_Temperature(adc_channels[sensor]);
        }
    }

    /* ==========================================
      TAHAP 2: HITUNG AVERAGE 5 SAMPLES
      ========================================== */

    for (uint8_t sensor = 0; sensor < NTC_COUNT; sensor++)
    {
        float sum = 0.0f;
        uint8_t valid = 1;

        for (uint8_t sample = 0; sample < RAW_SAMPLES; sample++)
        {
            float reading = raw_temperature_samples[sensor][sample];

            if (reading <= -100.0f)
            {
                valid = 0;
                break;
            }

            sum += reading;
        }

        if (valid)
        {
            average_temperature[sensor] = sum / RAW_SAMPLES;
        }
        else
        {
            average_temperature[sensor] = -999.0f;
        }

        *temperatures[sensor] = average_temperature[sensor];
    }

    /* ==========================================
      TAHAP 3: FORMAT DATA SERIAL
      5 RAW TEMPERATURE + 1 AVERAGE PER NTC
      ========================================== */

    measurement_cycle++;

    int offset = snprintf(
        uart_buffer,
        sizeof(uart_buffer),
        "C:%lu",
        (unsigned long)measurement_cycle
    );

    for (uint8_t sensor = 0; sensor < NTC_COUNT; sensor++)
    {
        if (offset < 0 || offset >= sizeof(uart_buffer))
        {
            break;
        }

        int written = snprintf(
            uart_buffer + offset,
            sizeof(uart_buffer) - offset,
            "|N%u:",
            sensor + 1
        );

        if (written < 0)
        {
            break;
        }

        offset += written;

        for (uint8_t sample = 0; sample < RAW_SAMPLES; sample++)
        {
            if (offset >= sizeof(uart_buffer))
            {
                break;
            }

            written = snprintf(
                uart_buffer + offset,
                sizeof(uart_buffer) - offset,
                "%.2f,",
                raw_temperature_samples[sensor][sample]
            );

            if (written < 0)
            {
                break;
            }

            offset += written;
        }

        if (offset < sizeof(uart_buffer))
        {
            written = snprintf(
                uart_buffer + offset,
                sizeof(uart_buffer) - offset,
                "%.2f",
                average_temperature[sensor]
            );

            if (written >= 0)
            {
                offset += written;
            }
        }
    }

    if (offset >= 0 && offset < sizeof(uart_buffer))
    {
        snprintf(
            uart_buffer + offset,
            sizeof(uart_buffer) - offset,
            "|END\r\n"
        );
    }

    /* ==========================================
      TAHAP 4: KIRIM DATA
      ========================================== */

    HAL_UART_Transmit(
        &huart1,
        (uint8_t *)uart_buffer,
        (uint16_t)strlen(uart_buffer),
        HAL_MAX_DELAY
    );

    usb_status = CDC_Transmit_FS(
        (uint8_t *)uart_buffer,
        (uint16_t)strlen(uart_buffer)
    );

    HAL_GPIO_TogglePin(GPIOC, GPIO_PIN_13);

}
 
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE2);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLM = 15;
  RCC_OscInitStruct.PLL.PLLN = 144;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV4;
  RCC_OscInitStruct.PLL.PLLQ = 5;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_1) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief ADC1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_ADC1_Init(void)
{

  /* USER CODE BEGIN ADC1_Init 0 */

  /* USER CODE END ADC1_Init 0 */

  ADC_ChannelConfTypeDef sConfig = {0};

  /* USER CODE BEGIN ADC1_Init 1 */

  /* USER CODE END ADC1_Init 1 */

  /** Configure the global features of the ADC (Clock, Resolution, Data Alignment and number of conversion)
  */
  hadc1.Instance = ADC1;
  hadc1.Init.ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV2;
  hadc1.Init.Resolution = ADC_RESOLUTION_12B;
  hadc1.Init.ScanConvMode = DISABLE;
  hadc1.Init.ContinuousConvMode = DISABLE;
  hadc1.Init.DiscontinuousConvMode = DISABLE;
  hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_NONE;
  hadc1.Init.ExternalTrigConv = ADC_SOFTWARE_START;
  hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;
  hadc1.Init.NbrOfConversion = 1;
  hadc1.Init.DMAContinuousRequests = DISABLE;
  hadc1.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
  if (HAL_ADC_Init(&hadc1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure for the selected ADC regular channel its corresponding rank in the sequencer and its sample time.
  */
  sConfig.Channel = ADC_CHANNEL_0;
  sConfig.Rank = 1;
  sConfig.SamplingTime = ADC_SAMPLETIME_84CYCLES;

  if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK)
  {
      Error_Handler();
  }

  /* USER CODE BEGIN ADC1_Init 2 */

  /* USER CODE END ADC1_Init 2 */

}

/**
  * @brief USART1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART1_UART_Init(void)
{

  /* USER CODE BEGIN USART1_Init 0 */

  /* USER CODE END USART1_Init 0 */

  /* USER CODE BEGIN USART1_Init 1 */

  /* USER CODE END USART1_Init 1 */
  huart1.Instance = USART1;
  huart1.Init.BaudRate = 115200;
  huart1.Init.WordLength = UART_WORDLENGTH_8B;
  huart1.Init.StopBits = UART_STOPBITS_1;
  huart1.Init.Parity = UART_PARITY_NONE;
  huart1.Init.Mode = UART_MODE_TX_RX;
  huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART1_Init 2 */

  /* USER CODE END USART1_Init 2 */

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOC, GPIO_PIN_13, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(OUT_spare_GPIO_Port, OUT_spare_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(LED_record_GPIO_Port, LED_record_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin : PC13 */
  GPIO_InitStruct.Pin = GPIO_PIN_13;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /*Configure GPIO pin : IN_spare_Pin */
  GPIO_InitStruct.Pin = IN_spare_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(IN_spare_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : OUT_spare_Pin */
  GPIO_InitStruct.Pin = OUT_spare_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(OUT_spare_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : LED_record_Pin */
  GPIO_InitStruct.Pin = LED_record_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(LED_record_GPIO_Port, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* Konfigurasi pin ADC untuk 8 NTC */
  GPIO_InitStruct.Pin = GPIO_PIN_0 | GPIO_PIN_1 |
                        GPIO_PIN_2 | GPIO_PIN_3 |
                        GPIO_PIN_4 | GPIO_PIN_5 |
                        GPIO_PIN_6 | GPIO_PIN_7;

  GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /* Konfigurasi PB0 untuk NTC ke-9 (Ambient) */
  GPIO_InitStruct.Pin = GPIO_PIN_0;
  GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
