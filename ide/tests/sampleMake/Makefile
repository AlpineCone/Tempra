CFLAGS = -g -Iinclude -DSCALE=2

.PHONY: all test clean

all: area

area: source/main.o source/shapes.o
	$(CC) -o $@ $^

source/%.o: source/%.c include/shapes.h
	$(CC) $(CFLAGS) -c -o $@ $<

test: area
	./area | grep 24

clean:
	rm -f area source/*.o
