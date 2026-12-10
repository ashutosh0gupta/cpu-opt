CFLAGS = -O2
all: compute membw cachechase ompmix
ompmix: ompmix.c
	$(CC) $(CFLAGS) -fopenmp -o $@ $<
clean:
	rm -f compute membw cachechase ompmix
