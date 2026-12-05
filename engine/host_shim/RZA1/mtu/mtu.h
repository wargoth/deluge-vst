#pragma once
#ifdef __cplusplus
inline const volatile unsigned short* TCNT[5] = {};
#else
static const volatile unsigned short* const TCNT[5] = {0};
#endif
