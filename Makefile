CC      = gcc
CFLAGS  = -Wall -Wextra -g -std=c11 -pthread
LDFLAGS = -lreadline
TARGET  = minishell
SRCS    = main.c parser.c
OBJS    = $(SRCS:.c=.o)

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

%.o: %.c parser.h
	$(CC) $(CFLAGS) -c $<

clean:
	rm -f $(OBJS) $(TARGET)
