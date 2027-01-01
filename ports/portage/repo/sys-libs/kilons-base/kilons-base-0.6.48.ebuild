EAPI=8
DESCRIPTION="kilons base package metadata"
SLOT="0"
KEYWORDS="amd64"
RESTRICT="strip"
S="${WORKDIR}"
src_unpack() { :; }
src_install() {
    insinto /usr/share/kilons
    printf '%s\n' "${PV}" > "${T}/release" || die
    doins "${T}/release"
}
