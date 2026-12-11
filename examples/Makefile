CFLAGS = -O2
all: compute membw cachechase ompmix numabw
numabw: numabw.c
	$(CC) $(CFLAGS) -pthread -o $@ $<
ompmix: ompmix.c
	$(CC) $(CFLAGS) -fopenmp -o $@ $<
clean:
	rm -f compute membw cachechase ompmix numabw
