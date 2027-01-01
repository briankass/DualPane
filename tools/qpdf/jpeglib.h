// Stands in for the JPEG library's header. DualPane never lets qpdf open or
// make JPEG pictures: those in a PDF are copied as they are. So the library
// isn't needed, only the names that qpdf's code mentions.
#pragma once

typedef unsigned int JDIMENSION;
typedef enum {
    JCS_UNKNOWN,
    JCS_GRAYSCALE,
    JCS_RGB,
    JCS_YCbCr,
    JCS_CMYK,
    JCS_YCCK
} J_COLOR_SPACE;
struct jpeg_compress_struct {
    int unused;
};
#ifndef FALSE
#define FALSE 0
#endif
inline void jpeg_set_quality(jpeg_compress_struct*, int, int) {}
