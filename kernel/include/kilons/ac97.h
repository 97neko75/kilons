#ifndef KILONS_AC97_H
#define KILONS_AC97_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
bool ac97_init(void);
bool ac97_available(void);
bool ac97_claim(void);
void ac97_release(void);
void ac97_poll(void);
bool ac97_writable(void);
int ac97_write(const void *,size_t);
bool ac97_capture_claim(void);
void ac97_capture_release(void);
bool ac97_capture_ready(void);
int ac97_capture_read(void *,size_t);
int ac97_capture_control(unsigned long,void *);
int ac97_control(unsigned long,void *);
/* Test harness substitutes port and physical memory access. */
#ifdef KILONS_AC97_TEST
uint8_t ac97_test_in8(uint16_t);
uint16_t ac97_test_in16(uint16_t);
uint32_t ac97_test_in32(uint16_t);
void ac97_test_out8(uint16_t,uint8_t);
void ac97_test_out16(uint16_t,uint16_t);
void ac97_test_out32(uint16_t,uint32_t);
#endif
#endif
