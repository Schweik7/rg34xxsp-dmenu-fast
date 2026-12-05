CC ?= arm-linux-gnueabihf-gcc
CFLAGS = -O2 -mthumb -mfloat-abi=hard -fPIC -Wall -Wextra
LDFLAGS = -shared -Wl,-soname,dmenu_fast.so -ldl

TARGET = prebuilt/dmenu_fast.so
SRC = src/dmenu_fast.c

all: $(TARGET)

$(TARGET): $(SRC)
	@mkdir -p prebuilt
	$(CC) $(CFLAGS) $(SRC) -o $(TARGET) $(LDFLAGS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
