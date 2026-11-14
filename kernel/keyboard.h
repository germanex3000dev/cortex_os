#ifndef KEYBOARD_H
#define KEYBOARD_H

#include <stdbool.h>
#include <stdint.h>

void keyboard_init(void);
void keyboard_handle_scancode(uint8_t scancode);
bool keyboard_getchar(char *out);

#endif
