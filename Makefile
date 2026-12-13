CC      := gcc
CFLAGS  := -std=c11 -O2 -Wall -Wextra -Wpedantic
TARGET  := pathfinder

.PHONY: all test run clean

all: $(TARGET)

$(TARGET): pathfinder.c
	$(CC) $(CFLAGS) $< -o $@

test: $(TARGET)
	./$(TARGET) --test

run: $(TARGET)
	./$(TARGET)

clean:
	rm -f $(TARGET)
