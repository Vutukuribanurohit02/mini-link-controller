#ifndef QEMU_IO_H
#define QEMU_IO_H

void qemu_putc(char c);
void qemu_exit(int code) __attribute__((noreturn));

#endif /* QEMU_IO_H */
