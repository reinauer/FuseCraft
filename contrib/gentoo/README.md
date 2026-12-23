# Gentoo ebuilds for FuseCraft

To install FuseCraft in a Gentoo Linux environment, copy the `dev-embedded`
directory structure to your local `${PORTDIR_OVERLAY}`, usually
`/usr/local/portage/`.

Afterwards, `emerge -NDuv lincupl` installs the current release of FuseCraft and
its dependencies.

You might need to enable the unstable keywords to be able to merge the package:
```
sudo mkdir -p /etc/portage/package.accept_keywords
echo "dev-embedded/lincupl ~amd64 ~x86" | \
    sudo tee -a /etc/portage/package.accept_keywords/lincupl
```

To use the live ebuild for the latest git, you have to unmask it first:
```
sudo mkdir -p /etc/portage/package.accept_keywords /etc/portage/package.unmask
echo "=dev-embedded/lincupl-9999 **" | \
    sudo tee -a /etc/portage/package.accept_keywords/lincupl
echo "=dev-embedded/lincupl-9999" | \
    sudo tee -a /etc/portage/package.unmask/lincupl
```

The package supports the following USE flags:

- doc: Build and install the QTHelp based documentation (depends on USE="gui")
- gui: Build and install the QT6 based graphical user interface
