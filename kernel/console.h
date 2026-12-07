#ifndef CONSOLE_H
#define CONSOLE_H

/*
 * kputchar: write one character to both the framebuffer console and the
 * serial port.  Defined in main.c (the text console lives there); used by
 * the syscall dispatcher so user programs print where the user can see it.
 */
void kputchar(char c);
void console_backspace(void);

#endif
