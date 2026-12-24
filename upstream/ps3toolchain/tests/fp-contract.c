/* ppu-gcc -O2 -ffp-contract=on -S fp-contract.c: the instructions each function must have. */
float left (float a, float b, float c, float d) { return a * b + c * d; }   /* fmuls (c, d), fmadds (a, b) */
float minus (float a, float b, float c, float d) { return a * b - c * d; }  /* fmuls (c, d), fmsubs (a, b) */
float right (float a, float b, float c) { return c - a * b; }               /* one fused; no fsubs */
float split (float a, float b, float c) { float t = a * b; return t + c; }  /* fmuls, fadds */
float paren (float a, float b, float c) { return (a * b) + c; }             /* fmadds */
double wide (double a, double b, double c) { return a * b + c; }            /* fmadd */
typedef double f64;
double named (f64 a, f64 b) { return a * b + 0.3; }                         /* fmadd; GCC 14 to 16 give fmul, fadd */
double named2 (f64 a, f64 b) { return 0.3 - a * b; }                        /* one fused; no fsub */
float dot (const float *a, const float *b, float s) { s += *a++ * *b++; return s; }  /* fmadds; GCC 14 to 16: fmuls, fadds */
float next (void);
float call (float s, float a) { s -= a * next (); return s; }               /* one fused; no fsubs */
