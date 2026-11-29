/* force-included in the ARM build: glibc declares its own fsqrt */
#include <math.h>
#define fsqrt sf64_fsqrt
