/* Unity configuration shared by host and target test builds. */
#ifndef UNITY_CONFIG_H
#define UNITY_CONFIG_H

#ifdef MLC_TARGET_QEMU
#include "qemu_io.h"
#define UNITY_OUTPUT_CHAR(c) qemu_putc((char)(c))
#define UNITY_OUTPUT_FLUSH()
#define UNITY_EXCLUDE_FLOAT
#define UNITY_EXCLUDE_DOUBLE
#endif

#define UNITY_INCLUDE_PRINT_FORMATTED

#endif /* UNITY_CONFIG_H */
