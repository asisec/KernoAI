CC      := gcc
CFLAGS  := -Wall -Wextra -O2 -I../../kernel/kerno_core
LDFLAGS :=

all: kerno-daemon kerno

kerno-daemon: kerno_daemon.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

kerno: kerno_cli.c kerno_report.c kerno_report.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ kerno_cli.c kerno_report.c $(LDFLAGS) -ljson-c

clean:
	rm -f kerno-daemon kerno
