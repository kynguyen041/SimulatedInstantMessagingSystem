CC = cc
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -O2
TARGET = message_server

.PHONY: all clean test submission
all: $(TARGET)
$(TARGET): src/message_server.c
	$(CC) $(CFLAGS) -o $@ $<
test: $(TARGET)
	python3 tests/stress_test.py
submission: 
	$(MAKE) clean
	zip -r submission.zip Makefile src/message_server.c README.txt ai_log.txt
clean:
	rm -f $(TARGET) submission.zip
