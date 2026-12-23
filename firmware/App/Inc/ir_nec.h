/* ir_nec.h - infrared receiver (PF8, EXTI) and transmitter (PB1, 38 kHz) using the NEC protocol. */
#ifndef IR_NEC_H
#define IR_NEC_H

#include <stdint.h>

typedef struct {
  uint8_t address;
  uint8_t command;
  uint8_t repeat;    /* 1 = NEC repeat code (button held) */
  uint8_t valid;     /* inverted bytes matched */
  uint32_t raw;
} ir_code_t;

void ir_init(void);                                   /* before the scheduler (creates the queue) */
int ir_receive(ir_code_t *out, uint32_t timeout_ms);  /* 1 if a frame arrived */
int ir_send(uint8_t address, uint8_t command);        /* non-blocking, ~68 ms on air; 0 if busy */
uint32_t ir_frames_received(void);
uint32_t ir_edges_seen(void);                         /* raw activity counter (wiring check) */

#endif
