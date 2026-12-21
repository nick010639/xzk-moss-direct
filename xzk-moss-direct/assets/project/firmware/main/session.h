#pragma once
#include "settings.h"

uint32_t clock_ms(void);
bool cancelled(void);
void state(const char *label);
const char *session_run(const Settings *cfg);
void session_stats(char *dst, unsigned len);
void network_stats(char *dst, unsigned len);
bool session_test_drop(void);
void session_pause(unsigned ms);
