/* JPEG decoding for Image.createImage (jpeg.c). */
#ifndef JVM_JPEG_H
#define JVM_JPEG_H
#include <stdint.h>

typedef struct JpegInfo {
    uint32_t width, height;
    uint32_t coefficient_size;  /* bytes jpeg_decode needs for coefficients; 0: none */
} JpegInfo;

/* Bytes of decoder state jpeg_info and jpeg_decode work in (8-aligned buffer). */
uint32_t jpeg_state_size(void);
/* 1 for a supported JPEG (baseline or progressive Huffman, 1 or 3 components). */
int jpeg_info(const uint8_t *data, uint32_t size, uint8_t *state, JpegInfo *info);
/* RGB565 pixels, width*height; coefficients: info.coefficient_size bytes, 8-aligned. */
int jpeg_decode(const uint8_t *data, uint32_t size, uint8_t *state, uint8_t *coefficients, uint16_t *out);

#endif
