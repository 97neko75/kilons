# Included after the upstream musl makefile. ldso/ objects are deliberately
# excluded: kilons uses its native ELF loader and runtime dlopen implementation.
.PHONY: kilons-pic
kilons-pic: $(LOBJS)
