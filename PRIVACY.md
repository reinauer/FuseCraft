# FuseCraft privacy

FuseCraft does not collect personal data or track users. It contains no
advertising, analytics or telemetry and does not require an account.
Designs, test vectors and simulation results are processed locally.

## Local files and settings

Designs and generated files stay in the locations you choose on your computer.
The desktop applications store preferences, recent-file information and, in
the sandboxed macOS build, file-access bookmarks locally. These bookmarks let
the application reopen files and project folders you have authorized.

FuseCraft Web runs a local server on the loopback interface. Your browser connects
to that server to edit files and run the local compiler and simulator. It is
not a hosted service and does not upload your workspace to a project server.

## Update checks

The direct-download Mac app can check GitHub for a new FuseCraft release. It
asks once, on its second launch, whether to check automatically; the choice
can be changed under Options > Check for Updates Automatically, and
FuseCraft > Check for Updates... checks once on request. A check downloads the
update feed from the project's GitHub releases. Like any web request it
reveals your IP address, and the request headers name the FuseCraft and macOS
versions. No system profile, project contents or identifiers are sent.
Updates are downloaded from GitHub only after you agree and are installed
only if they carry the project's signature. The App Store, Linux and Windows
builds do not check for updates themselves.

## External services

Links opened in your browser, App Store downloads and updates, and information
you choose to submit in a public issue are handled by their respective
services. Tools you configure yourself in the direct-download application may
also have their own behavior and privacy policies.

For privacy questions, contact the maintainer through the
[FuseCraft project](https://github.com/reinauer/FuseCraft). Do not include private
designs or personal information in a public issue.
