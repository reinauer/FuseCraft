# Coverity Scan

The `Coverity Scan` workflow captures a clean Linux GCC/G++ build of the
command-line tools, ATF150x fitters and Qt applications. The generated device
decoder source is compiled during capture. It uses the normal generated
device library and does not need optional source-library fixtures.

## Setup

Register the project in [Coverity Scan](https://scan.coverity.com/github).
The default project name is `reinauer/FuseCraft`. If the registered name differs,
set the repository Actions variable `COVERITY_SCAN_PROJECT` to that exact name.

Add two [repository Actions secrets](https://github.com/reinauer/FuseCraft/settings/secrets/actions):

- `COVERITY_SCAN_TOKEN`: the token from this project's Coverity settings.
- `COVERITY_SCAN_EMAIL`: the notification email associated with the scan.

Tokens belong to the registered Coverity project. Use FuseCraft's token rather
than a token for another repository.

## Running and reviewing scans

The workflow runs on pushes to `main`. To submit the initial baseline or
repeat a scan, select **Actions → Coverity Scan → Run workflow**.
Missing credentials fail before downloading tools or building.

Each run uses a freshly extracted tool installation and performs a clean
build. The source commit identifies the submission. Build logs, CMake
configuration and compilation commands are retained as workflow artifacts.

Coverity analyzes submitted builds asynchronously. Check the completed
analysis and captured file coverage in the project dashboard; a successful
capture/upload is not a completed analysis or a zero-defect result. Use the
first completed analysis as the baseline and review newly detected defects
on subsequent submissions. The workflow's C/C++ build capture does not cover
the Python device-language compiler.
