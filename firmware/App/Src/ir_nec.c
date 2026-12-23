/*
 * ir_nec.c - NEC infrared remote protocol.
 *
 * Receive: the demodulating receiver on PF8 pulls the line LOW during each 38 kHz burst.
 *   Intervals between falling edges (TIM2, 1 us): 13.5 ms = start, 11.25 ms = repeat,
 *   1.125 ms = bit 0, 2.25 ms = bit 1; 32 bits LSB first: address, ~address, command, ~command.
 * Transmit: TIM1_CH3N (PB1, AF1) makes the 38 kHz / 33 % carrier; TIM7 in one-pulse mode times
 *   each mark/space and switches PB1 between the timer (mark) and a low GPIO (space).
 */
#include "ir_nec.h"

#include "FreeRTOS.h"
#include "board_pins.h"
#include "bsp.h"
#include "queue.h"

static QueueHandle_t rx_queue;
static volatile uint32_t frames, edges;

/* ------------------------------------------------------------------ receive ---- */
static uint32_t last_edge, bits;
static int nbits = -1;   /* -1 = waiting for a start code */

static int near(uint32_t v, uint32_t target, uint32_t tol) { return v + tol >= target && v <= target + tol; }

void ir_rx_isr(void)
{
  uint32_t now = bsp_micros();
  uint32_t dt = now - last_edge;
  last_edge = now;
  edges++;
  ir_code_t code = {0};
  BaseType_t woken = pdFALSE;

  if (near(dt, 13500, 1200)) {          /* start */
    nbits = 0;
    bits = 0;
  } else if (near(dt, 11250, 1000) && nbits < 0) {   /* repeat code */
    code.repeat = 1;
    code.valid = 1;
    xQueueSendFromISR(rx_queue, &code, &woken);
  } else if (nbits >= 0) {
    if (near(dt, 1125, 300))
      nbits++;
    else if (near(dt, 2250, 400))
      bits |= 1u << nbits++;
    else
      nbits = -1;                       /* noise: wait for the next start */
    if (nbits == 32) {
      code.raw = bits;
      code.address = (uint8_t)bits;
      code.command = (uint8_t)(bits >> 16);
      code.valid = ((uint8_t)(bits >> 8) == (uint8_t)~code.address) &&
                   ((uint8_t)(bits >> 24) == (uint8_t)~code.command);
      frames++;
      xQueueSendFromISR(rx_queue, &code, &woken);
      nbits = -1;
    }
  }
  portYIELD_FROM_ISR(woken);
}

int ir_receive(ir_code_t *out, uint32_t timeout_ms)
{
  return xQueueReceive(rx_queue, out, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

uint32_t ir_frames_received(void) { return frames; }
uint32_t ir_edges_seen(void) { return edges; }

/* ----------------------------------------------------------------- transmit ---- */
#define MAX_SEG 68
static uint16_t seg_us[MAX_SEG];
static volatile int seg_count, seg_index;

static void tx_pin_carrier(int on)
{
  /* MODER for PB1: 10 = alternate function (TIM1_CH3N carrier), 01 = output (driven low) */
  uint32_t m = IR_TX_PORT->MODER & ~(3u << (1 * 2));
  IR_TX_PORT->MODER = m | ((on ? 2u : 1u) << (1 * 2));
}

static void start_segment(void)
{
  tx_pin_carrier((seg_index & 1) == 0);   /* even segments are marks */
  TIM7->ARR = seg_us[seg_index] - 1u;
  TIM7->CNT = 0;
  TIM7->CR1 = TIM_CR1_OPM | TIM_CR1_CEN;
}

void TIM7_IRQHandler(void)
{
  TIM7->SR = 0;
  if (++seg_index < seg_count) {
    start_segment();
  } else {
    tx_pin_carrier(0);
    seg_count = 0;
  }
}

int ir_send(uint8_t address, uint8_t command)
{
  if (seg_count)
    return 0;
  uint32_t data = address | ((uint32_t)(uint8_t)~address << 8) | ((uint32_t)command << 16) |
                  ((uint32_t)(uint8_t)~command << 24);
  int n = 0;
  seg_us[n++] = 9000;
  seg_us[n++] = 4500;
  for (int i = 0; i < 32; i++) {
    seg_us[n++] = 560;
    seg_us[n++] = (data >> i) & 1 ? 1690 : 560;
  }
  seg_us[n++] = 560;   /* final mark */
  seg_index = 0;
  seg_count = n;
  start_segment();
  return 1;
}

/* --------------------------------------------------------------------- init ---- */
void ir_init(void)
{
  rx_queue = xQueueCreate(8, sizeof(ir_code_t));

  /* RX: PF8 input with pull-up, falling-edge EXTI8 */
  GPIO_InitTypeDef g = {0};
  g.Pin = IR_RX_PIN;
  g.Mode = GPIO_MODE_IT_FALLING;
  g.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(IR_RX_PORT, &g);
  HAL_NVIC_SetPriority(EXTI9_5_IRQn, 6, 0);
  HAL_NVIC_EnableIRQ(EXTI9_5_IRQn);

  /* TX carrier: TIM1 (APB2 timer clock 168 MHz) -> 38 kHz, CH3N 33 % duty */
  __HAL_RCC_TIM1_CLK_ENABLE();
  TIM1->CR1 = 0;
  TIM1->PSC = 0;
  TIM1->ARR = 4421 - 1;
  TIM1->CCR3 = 1474;
  TIM1->CCMR2 = (TIM1->CCMR2 & ~(TIM_CCMR2_OC3M | TIM_CCMR2_CC3S)) | (6u << TIM_CCMR2_OC3M_Pos) | TIM_CCMR2_OC3PE;
  TIM1->CCER = TIM_CCER_CC3NE;   /* only the complementary output: OC3N = OC3REF */
  TIM1->BDTR = TIM_BDTR_MOE;
  TIM1->EGR = TIM_EGR_UG;
  TIM1->CR1 = TIM_CR1_CEN;

  g.Pin = IR_TX_PIN;
  g.Mode = GPIO_MODE_AF_PP;
  g.Pull = GPIO_NOPULL;
  g.Speed = GPIO_SPEED_FREQ_LOW;
  g.Alternate = GPIO_AF1_TIM1;
  HAL_GPIO_WritePin(IR_TX_PORT, IR_TX_PIN, GPIO_PIN_RESET);
  HAL_GPIO_Init(IR_TX_PORT, &g);
  tx_pin_carrier(0);

  /* TX timing: TIM7 at 1 MHz (APB1 timer clock 84 MHz), one-pulse, update interrupt */
  __HAL_RCC_TIM7_CLK_ENABLE();
  TIM7->CR1 = 0;
  TIM7->PSC = 84 - 1;
  TIM7->EGR = TIM_EGR_UG;
  TIM7->SR = 0;
  TIM7->DIER = TIM_DIER_UIE;
  HAL_NVIC_SetPriority(TIM7_IRQn, 6, 0);
  HAL_NVIC_EnableIRQ(TIM7_IRQn);
}

void EXTI9_5_IRQHandler(void)
{
  if (__HAL_GPIO_EXTI_GET_IT(IR_RX_PIN)) {
    __HAL_GPIO_EXTI_CLEAR_IT(IR_RX_PIN);
    if (rx_queue)
      ir_rx_isr();
  }
}
