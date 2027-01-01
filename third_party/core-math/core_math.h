#pragma once
/* The functions of this folder. `cr` is for correctly rounded: the answer is the float nearest to
   the exact one (cr_log2: the double), so there is only one that is right. */

#ifdef __cplusplus
extern "C" {
#endif

float cr_sinf(float x);
float cr_cosf(float x);
void cr_sincosf(float x, float* sine, float* cosine);
float cr_tanf(float x);
float cr_atanf(float x);
float cr_atan2f(float y, float x);
float cr_logf(float x);
float cr_log10f(float x);
float cr_exp2f(float x);
double cr_log2(double x);

#ifdef __cplusplus
}
#endif
