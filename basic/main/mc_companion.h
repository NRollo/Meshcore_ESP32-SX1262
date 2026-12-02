#pragma once

/* MeshCore companion firmware: a MeshCore node that a phone app (BLE) drives.
 * Starts the mesh task, which owns the radio, the mesh state and the BLE link. */

#include <stdbool.h>

bool mc_companion_start(void);
