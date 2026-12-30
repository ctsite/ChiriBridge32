# chb_ota

Firmware updates: release check at the build options' update URL (`CHB_OTA_URL`; official images read the project site's `release.json`, or `beta.json` on the Beta channel) for this build's asset, download and upload streamed into the inactive OTA slot, rejection of damaged images, of images for another chip or flash size and, unless Official Versions Only is off, of images the project didn't sign (`chb_ota_slot.c`), and the post-update self-test that marks the image valid or rolls back.

Depends on: `chb_core`, `chb_net`, `chb_settings`.

Spec: [firmware-update.md](../../docs/firmware-update.md)
