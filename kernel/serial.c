#include "serial.h"
#include "io.h"

static void serial_init_port(void) {
    outb(0x3F8 + 1, 0x00); /* disable interrupts */
    outb(0x3F8 + 3, 0x80); /* enable DLAB */
    outb(0x3F8 + 0, 0x03); /* divisor low: 38400 baud */
    outb(0x3F8 + 1, 0x00); /* divisor high */
    outb(0x3F8 + 3, 0x03); /* 8N1 */
    outb(0x3F8 + 2, 0xC7); /* enable + clear FIFOs */
    outb(0x3F8 + 4, 0x03); /* RTS/DSR */
}

void serial_init(void) {
    serial_init_port();
}

void serial_putc(char c) {
    while ((inb(0x3F8 + 5) & 0x20) == 0) {
    }
    outb(0x3F8, (uint8_t)c);
}

void serial_write(const char *s) {
    while (*s != '\0') {
        if (*s == '\n') {
            serial_putc('\r');
        }
        serial_putc(*s++);
    }
}

void serial_write_hex(uint64_t value) {
    static const char digits[] = "0123456789ABCDEF";

    serial_write("0x");
    for (int shift = 60; shift >= 0; shift -= 4) {
        serial_putc(digits[(value >> shift) & 0xF]);
    }
}
