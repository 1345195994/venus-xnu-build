#ifndef VENUS_TOUCH_TEST_SUPPORT_H
#define VENUS_TOUCH_TEST_SUPPORT_H

#include <stdio.h>
#include <stdlib.h>

static unsigned checks;

#define CHECK(condition) do { \
	++checks; \
	if (!(condition)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", \
		    __FILE__, __LINE__, #condition); \
		exit(1); \
	} \
} while (0)

#endif
