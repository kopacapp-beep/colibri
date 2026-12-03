// version.h - the one place the version lives.
//
// app.rc builds the VERSIONINFO block from these numbers and the console writes the
// same string into its footer link, so Explorer, Apps & Features, the installer and
// the window can never disagree about which build this is. Bump all four together.
#pragma once

#define KOPAC_VERSION_MAJOR 1
#define KOPAC_VERSION_MINOR 4
#define KOPAC_VERSION_PATCH 1
#define KOPAC_VERSION_BUILD 0

#define KOPAC_VERSION_A "1.4.1"
#define KOPAC_VERSION_W L"1.4.1"
