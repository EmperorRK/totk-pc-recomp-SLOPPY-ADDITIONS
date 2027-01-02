// Motion from a server in the network instead of the gamepad's own sensors (motion_server = address): a phone app, or a
// program that reads a handheld's gyro. They speak the Cemuhook protocol, also called DSU.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { MOTION_SERVER_OFF, MOTION_SERVER_BAD, MOTION_SERVER_WAITING, MOTION_SERVER_SENDS };   // BAD: no such address
int motion_server_state(void);                        // any thread; for the menu
int motion_server_on(void);                           // motion_server is set: the gamepad's sensors are not asked
int motion_server_read(float acc[3], float gyro[3]);  // the newest sample in SDL's axes and units, each one only once

// "address[:port][/controller]" taken apart; 0 when it is not that
typedef struct { char host[128]; int port, pad; } MotionServerPlace;
int motion_server_place(const char *text, MotionServerPlace *out);
// The two packets. ask: what makes the server send the motion of one of its controllers for some seconds. answer: a
// sample of that controller, in SDL's axes and units, and its number; 0 for anything else.
enum { MOTION_SERVER_ASK_SIZE = 28, MOTION_SERVER_ANSWER_SIZE = 100 };
void motion_server_ask(uint8_t out[MOTION_SERVER_ASK_SIZE], uint32_t client, int pad);
int motion_server_answer(const uint8_t *packet, size_t size, int pad, float acc[3], float gyro[3], uint32_t *number);
