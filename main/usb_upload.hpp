#pragma once

void usb_upload_start(void);

// rm refuses a file this returns true for (the file the video player has open: with FATFS_FS_LOCK off,
// FatFs would free its clusters under the reader). nullptr: no check.
void usb_upload_set_in_use_check(bool (*in_use)(const char *path));

// True while the SD card upload protocol is in use: a frame came in the last few seconds (an upload, a
// listing or a screenshot). The board does not sleep then. Any task.
bool usb_upload_busy(void);
