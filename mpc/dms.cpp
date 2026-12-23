/*
 * DMS disk images -> plain image in memory. Glue for xDMS (public domain, Andre Rodrigues de la Rocha), taken from the
 * Amiberry-Lite source by ci/build.sh. This file stands in for the emulator's own headers. GPLv3 or later.
 */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include "zfile.h"
#include "cdata.h"
#include "pfile.h"

extern "C" long dms_read(const char *path, uint8_t *out, long max)
{
	zfile in = { fopen(path, "rb") }, tmp = { tmpfile() };
	long n = 0;
	if (in.f && tmp.f && DMS_Process_File(&in, &tmp, CMD_UNPACK, OPT_VERBOSE, 0, 0, 0, nullptr) == NO_PROBLEM)
	{
		rewind(tmp.f);
		n = static_cast<long>(fread(out, 1, static_cast<size_t>(max), tmp.f));
	}
	if (in.f) fclose(in.f);
	if (tmp.f) fclose(tmp.f);
	return n;
}
