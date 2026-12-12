#pragma once
/* Override only Sunshine's monitor metadata; retain the real graphics APIs. */
int input_geometry_start(int width, int height);
const char *input_geometry_name(void);
void input_geometry_stop(void);
