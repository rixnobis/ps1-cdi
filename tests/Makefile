# The test modules, from their source. Needs binutils for m68k.
M68K = m68k-linux-gnu-

%.mod: %.s ../tools/mkmodule.py
	$(M68K)as -m68000 -o $*.o $<
	$(M68K)objcopy -O binary -j .text $*.o $*.bin
	python3 ../tools/mkmodule.py $*.bin $@
	rm $*.o $*.bin

# The picture of fox.s. This one needs numpy and Pillow for Python too.
fox.mod: fox.rl7
fox.rl7: fox.py
	python3 fox.py .

all: hello.mod fox.mod
.PHONY: all
