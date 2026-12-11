#ifndef FIRMWARE_VERSION_H
#define FIRMWARE_VERSION_H

/*
 * The firmware version of this repository, shared by all projects.
 *
 * This single value is
 *  - reported to the OpenEPaperLink AP (BLE advertisement / 802.15.4 TagInfo),
 *  - shown on the boot/status screen of the tag as "FW: v0053",
 *  - used as the GitHub release tag ("v0053") by
 *    .github/workflows/build-release.yml.
 *
 * So bump this one define, nothing else. The CI build fails if a project
 * defines its own FIRMWARE_VERSION again.
 */
#define FIRMWARE_VERSION 0x0053

#endif /* FIRMWARE_VERSION_H */
