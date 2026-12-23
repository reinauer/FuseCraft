# Gentoo ebuilds for FuseCraft

To install FuseCraft in a Gentoo Linux environment, copy the `dev-embedded`
directory structure to your local `${PORTDIR_OVERLAY}`, usually
`/usr/local/portage/`.

Afterwards, `emerge -NDuv fusecraft` installs the current release of FuseCraft and
its dependencies.

You might need to enable the unstable keywords to be able to merge the package:
```
sudo mkdir -p /etc/portage/package.accept_keywords
echo "dev-embedded/fusecraft ~amd64 ~x86" | \
    sudo tee -a /etc/portage/package.accept_keywords/fusecraft
```

To use the live ebuild for the latest git, you have to unmask it first:
```
sudo mkdir -p /etc/portage/package.accept_keywords /etc/portage/package.unmask
echo "=dev-embedded/fusecraft-9999 **" | \
    sudo tee -a /etc/portage/package.accept_keywords/fusecraft
echo "=dev-embedded/fusecraft-9999" | \
    sudo tee -a /etc/portage/package.unmask/fusecraft
```

FuseCraft was called LinCUPL up to version 2.1, and dev-embedded/lincupl
still installs LinCUPL 2.1.0. The two packages install the same programs;
emerging fusecraft takes lincupl out, and this drops it from the world set:
```
sudo emerge --deselect dev-embedded/lincupl
sudo emerge -NDuv fusecraft
```

`fusecraft-9999.ebuild` is the only ebuild of dev-embedded/fusecraft; each
release is a symlink to it, named for the version, such as
`fusecraft-3.0.0.ebuild`. A release builds from
`fusecraft-v<version>-source.tar.gz`, the complete source archive that the
release job attaches to the GitHub release (listed in its `SHA256SUMS`).
Unlike GitHub's tag tarball it includes the `third_party/openmachxl`
submodule, so no ebuild names a commit of its own. For a new release, add
the symlink and record the archive's checksum once the release is published:

```
ln -s fusecraft-9999.ebuild fusecraft-X.Y.Z.ebuild
ebuild fusecraft-X.Y.Z.ebuild manifest
```

The manifest of fusecraft-3.0.0 gets the checksum of its source archive once
v3.0.0 is released.

The package supports the following USE flags:

- doc: Build and install the QTHelp based documentation (depends on USE="gui")
- gui: Build and install the QT6 based graphical user interface
