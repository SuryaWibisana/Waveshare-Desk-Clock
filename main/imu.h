#pragma once
#include <stdbool.h>

/* QMI8658 accelerometer, used for auto-rotation. Needs the shared I2C bus. */
void imu_init(void);

/* true if the sensor was found */
bool imu_present(void);

/* Angle of gravity in the screen plane (degrees, 0..359) and whether the
   board is lying flat (then the angle is meaningless). */
bool imu_get_angle(float *deg, bool *flat);

/* Suggested rotation 0..3 (x90°) for auto mode, or -1 if unknown / flat.
   Uses ref_deg (angle recorded when upright) and the reverse flag from settings. */
int imu_auto_rotation(void);

/* Lying face down for more than a second (direction setting in settings). */
bool imu_face_down(void);

/* Raw Z acceleration in g (for the dashboard). */
float imu_get_z(void);

/* Smoothed acceleration in g, chip temperature in deg C. */
void imu_get_accel(float *x, float *y, float *z);
float imu_get_temp(void);

/* true once after two taps on the clock / its table were felt */
bool imu_take_double_tap(void);
