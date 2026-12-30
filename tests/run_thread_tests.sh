#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc=${CC:-cc}
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include \
    tests/host_thread_state_test.c kernel/process/process.c -o "$tmp/state"
"$tmp/state"
for mode in bss mixed; do
    flag=
    [ "$mode" != bss ] || flag=-DTLS_BSS_ONLY
    "$cc" -std=c11 -ffreestanding -fno-pie -fno-stack-protector -ftls-model=local-exec \
        $flag -c tests/thread_tls_fixture.c -o "$tmp/$mode.o"
    ld -T system/init/user.ld -o "$tmp/$mode.elf" "$tmp/$mode.o"
done
python3 - "$tmp" <<'PY'
import pathlib, struct, sys
root=pathlib.Path(sys.argv[1])
data=(root/'mixed.elf').read_bytes()
phoff=struct.unpack_from('<Q',data,32)[0]
entsize,num=struct.unpack_from('<HH',data,54)
for i in range(num):
    off=phoff+i*entsize
    if struct.unpack_from('<I',data,off)[0]==7:
        for name,field,value in [('align',48,3),('size',40,1024*1024+1),
                                 ('offset',8,2**63),('filesz',32,2**63)]:
            bad=bytearray(data)
            struct.pack_into('<Q',bad,off+field,value)
            (root/(name+'.elf')).write_bytes(bad)
        break
else:
    raise SystemExit('missing PT_TLS')
PY
"$cc" -std=c11 -D_GNU_SOURCE -DKILONS_HOST_TEST -DKILONS_DIAGNOSTIC=0 -O2 -Wall -Wextra -Werror \
    -ffunction-sections -fdata-sections -Ikernel/include tests/host_thread_tls_test.c \
    kernel/process/process.c -Wl,--gc-sections -o "$tmp/tls"
"$tmp/tls" "$tmp/bss.elf" "$tmp/mixed.elf" "$tmp/align.elf" "$tmp/size.elf" \
    "$tmp/offset.elf" "$tmp/filesz.elf"
