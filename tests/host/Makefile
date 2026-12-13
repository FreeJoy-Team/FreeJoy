CC ?= cc
SRC = ../../application/Src
SOURCES = test.c $(addprefix $(SRC)/,config.c buttons.c encoders.c shift_registers.c axis_to_buttons.c simhub.c led_effects.c)
CFLAGS ?= -O2 -g
check:
	$(CC) -std=c11 -Wall -Wextra $(CFLAGS) -include mock.h -I../../application/Inc $(SOURCES) -o test-freejoy
	./test-freejoy
	$(CC) -std=c11 -Wall -Wextra $(CFLAGS) -I../../application/Inc -I../../Drivers/STM32_USB-FS-Device_Driver/inc test_usb.c -o test-usb
	./test-usb
.PHONY: check
