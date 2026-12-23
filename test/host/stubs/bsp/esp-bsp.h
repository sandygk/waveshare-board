#pragma once

const char *sim_mount_point(void);

#define BSP_SD_MOUNT_POINT sim_mount_point()
