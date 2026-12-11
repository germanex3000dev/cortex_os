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

static volatile uint8_t rx_buf[256];
static volatile uint8_t rx_head = 0;
static volatile uint8_t rx_tail = 0;
static volatile bool rx_overflow = false;

void serial_init(void) {
    serial_init_port();
    /* Receive enable, no interrupts (we poll). */
    outb(0x3F8 + 3, 0x80); /* enable DLAB (temporarily) */
    outb(0x3F8 + 1, 0x00); /* no interrupts */
    outb(0x3F8 + 3, 0x03); /* 8N1, clear buffers */
    outb(0x3F8 + 2, 0xC7); /* enable + clear FIFOs */
    outb(0x3F8 + 4, 0x03); /* RTS/DSR */
    /* Re-set baud rate after DLAB toggle. */
    outb(0x3F8 + 3, 0x80);
    outb(0x3F8 + 0, 0x03);
    outb(0x3F8 + 1, 0x00);
    outb(0x3F8 + 3, 0x03);
}

void serial_poll(void) {
    /* Check for received data on COM1. */
    uint8_t lsr = inb(0x3F8 + 5);
    /* Machines with no UART at COM1 read 0xFF (floating ISA bus); 0x00 means
     * the port is not ready. Both must not be mistaken for "data available",
     * otherwise programs reading input get an endless stream of 0xFF bytes. */
    if (lsr == 0x00 || lsr == 0xFF || (lsr & 0x01) == 0) {
        return; /* no port or no data */
    }
    uint8_t c = inb(0x3F8 + 0);
    uint8_t next = (rx_head + 1) % 256;
    if (next == rx_tail) {
        rx_overflow = true;
        return;
    }
    rx_buf[rx_head] = c;
    rx_head = next;
}

bool serial_getchar(char *out) {
    if (rx_head == rx_tail) {
        return false;
    }
    *out = (char)rx_buf[rx_tail];
    rx_tail = (rx_tail + 1) % 256;
    return true;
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
