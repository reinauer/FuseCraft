# Copyright 2026 Torsten Kurbad and the Gentoo Authors
# Distributed under the terms of the GNU General Public License v2

EAPI=8

CMAKE_BUILD_TYPE="Release"
PYTHON_COMPAT=( python3_{11..16} )

inherit cmake python-any-r1 xdg-utils

DESCRIPTION="Development suite to design and simulate GALs, PALs, ..."
HOMEPAGE="https://github.com/reinauer/FuseCraft"
MY_PN="FuseCraft"

if [ "${PV}" == "9999" ] ; then
        inherit git-r3
        EGIT_REPO_URI="https://github.com/reinauer/${MY_PN}.git"
else
	# GitHub's tag tarball leaves out the third_party/openmachxl submodule
	# (machfitr): fetch the commit v${PV} points at and put it in place.
	OPENMACHXL_COMMIT="f4bff6283424d4b0ebc70c5f41eb8c05f9cb1622"
	SRC_URI="
		https://github.com/reinauer/${MY_PN}/archive/refs/tags/v${PV}.tar.gz -> ${P}.tar.gz
		https://github.com/reinauer/OpenMachXL/archive/${OPENMACHXL_COMMIT}.tar.gz -> openmachxl-${OPENMACHXL_COMMIT}.tar.gz
	"
	KEYWORDS="~amd64 ~x86"
	S="${WORKDIR}/${MY_PN}-${PV}"
fi

LICENSE="BSD-2"
SLOT="0"

IUSE="+doc +gui"

REQUIRED_USE="doc? ( gui )"

RDEPEND="
	!dev-embedded/lincupl
	gui? (
		dev-qt/qtbase:6[gui,widgets]
		doc? (
			dev-qt/qttools:6
		)
	)
"
DEPEND="${RDEPEND}"
BDEPEND="${PYTHON_DEPS}"

DOCS=( LICENSE README.md )

src_prepare() {
	if [ "${PV}" != "9999" ] ; then
		rmdir "${S}/third_party/openmachxl" || die
		mv "${WORKDIR}/OpenMachXL-${OPENMACHXL_COMMIT}" \
			"${S}/third_party/openmachxl" || die
	fi
	cmake_src_prepare
}

src_configure() {
	local mycmakeargs=(
                -DFUSECRAFT_USE_QTHELP=$(usex doc)
                -DFUSECRAFT_BUILD_GUI=$(usex gui)
        )

	cmake_src_configure
}

pkg_postinst() {
        xdg_desktop_database_update
        xdg_mimeinfo_database_update
        xdg_icon_cache_update
}

pkg_postrm() {
        xdg_desktop_database_update
        xdg_mimeinfo_database_update
        xdg_icon_cache_update
}
