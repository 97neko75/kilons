EAPI=8
DESCRIPTION="Native kilons C toolchain package example"
SLOT="0"
KEYWORDS="amd64"
RDEPEND="sys-libs/kilons-base"
RESTRICT="strip"
S="${WORKDIR}"
src_unpack() { :; }
src_compile() {
    ${CC} "${FILESDIR}/hello.c" ${CFLAGS} ${LDFLAGS} -o hello || die
}
src_install() { newbin hello kilons-hello; }
