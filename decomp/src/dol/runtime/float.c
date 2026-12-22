/* MSL float.c: the bit patterns behind NAN, HUGE_VAL and the <float.h> limits. */

#ifdef TARGET_PS3
#define FLOAT_WORD unsigned int /* long has 8 bytes */
#else
#define FLOAT_WORD unsigned long
#endif

FLOAT_WORD __float_nan[] = {0x7FFFFFFF};
FLOAT_WORD __float_huge[] = {0x7F800000};
FLOAT_WORD __double_min[] = {0x00100000, 0};
FLOAT_WORD __double_max[] = {0x7FEFFFFF, 0xFFFFFFFF};
FLOAT_WORD __double_huge[] = {0x7FF00000, 0};
FLOAT_WORD __extended_min[] = {0x00100000, 0};
FLOAT_WORD __extended_max[] = {0x7FEFFFFF, 0xFFFFFFFF};
