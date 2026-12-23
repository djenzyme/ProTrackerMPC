/*
 * unpack-disks <folder with .adf files> <folder to unpack into>
 *
 * Unpacks every AmigaDOS (OFS/FFS) disk image into a folder of its own, named after the image. A folder that is
 * already there is left alone. ProTracker's file list only shows files called mod.* or *.mod, so songs with other
 * names get .mod (or .pp when packed with PowerPacker) added. Disks without AmigaDOS files are reported and skipped.
 *
 * No libraries. Part of ProTrackerMPC (from OctaMEDMPC), GPLv3 or later.
 */
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

enum { BLOCK = 512, BLOCKS = 1760, ROOT = 880 };
static uint8_t disk[BLOCKS * BLOCK];
static int fastFs, failed, budget, unpacked;

static uint32_t be(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t word(uint32_t block, int i) { return block < BLOCKS ? be(disk + block * BLOCK + i * 4) : 0; }

static int loadDisk(const char *path) {
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	size_t n = fread(disk, 1, sizeof disk, f);
	fclose(f);
	fastFs = disk[3] & 1;
	return n == sizeof disk && !memcmp(disk, "DOS", 3);
}

/* Amiga name (Latin-1) -> UTF-8 file name that also works on exFAT; 0 = refuse */
static int hostName(uint32_t block, char *out) {
	const uint8_t *p = disk + block * BLOCK + 432;
	int n = p[0], o = 0;
	if (n < 1 || n > 30)
		return 0;
	for (int i = 1; i <= n; i++) {
		uint8_t c = p[i];
		if (c < 32 || strchr("/\\:*?\"<>|", c))
			c = '_';
		if (c >= 0x80) {
			out[o++] = (char)(0xC0 | c >> 6);
			out[o++] = (char)(0x80 | (c & 0x3F));
		} else
			out[o++] = (char)c;
	}
	out[o] = 0;
	return strcmp(out, ".") && strcmp(out, "..");
}

static void writeFile(uint32_t header, const char *path) {
	struct stat st;
	if (stat(path, &st) == 0)
		return;
	FILE *f = fopen(path, "wb");
	if (!f) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		failed = 1;
		return;
	}
	uint32_t left = word(header, 81);
	for (uint32_t b = header; b && b < BLOCKS && left && budget-- > 0; b = word(b, 126))
		for (uint32_t k = 0; k < word(b, 2) && k < 72 && left; k++) {
			uint32_t d = word(b, 77 - (int)k), room = fastFs ? 512 : 488;
			if (d < 2 || d >= BLOCKS) {
				failed = 1;
				break;
			}
			uint32_t n = left < room ? left : room;
			if (fwrite(disk + d * BLOCK + (fastFs ? 0 : 24), 1, n, f) != n)
				failed = 1;
			left -= n;
		}
	if (fclose(f) || left) {
		fprintf(stderr, "%s: incomplete\n", path);
		failed = 1;
		remove(path);
	}
}

/* .mod or .pp for a song whose name doesn't show it */
static const char *songSuffix(uint32_t header, const char *name) {
	size_t n = strlen(name);
	uint32_t size = word(header, 81), room = fastFs ? 512 : 488;
	const char *known[] = { "mod.", "stk.", "m15.", "nst.", "ust.", "pp.", "nt." };
	for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
		size_t l = strlen(known[i]) - 1;
		if (!strncasecmp(name, known[i], l + 1) || (n > l && name[n - l - 1] == '.' && !strncasecmp(name + n - l, known[i], l)))
			return "";
	}
	uint32_t first = word(header, 77);
	if (size > 100 && first >= 2 && first < BLOCKS && !memcmp(disk + first * BLOCK + (fastFs ? 0 : 24), "PP20", 4))
		return size > 2000 ? ".pp" : "";
	if (size < 2108)
		return "";
	uint32_t d = word(header, 77 - (int)(1080 / room));
	if (d < 2 || d >= BLOCKS)
		return "";
	char id[4];
	for (uint32_t i = 0; i < 4; i++) {
		uint32_t at = 1080 % room + i;	/* never crosses a block: 104 or 56 */
		id[i] = (char)disk[d * BLOCK + (fastFs ? 0 : 24) + at];
	}
	return !memcmp(id, "M.K.", 4) || !memcmp(id, "M!K!", 4) || !memcmp(id, "FLT4", 4) || !memcmp(id, "4CHN", 4) || !memcmp(id, "N.T.", 4) ? ".mod" : "";
}

static void walk(uint32_t dir, const char *to, int depth) {
	char name[64], path[4096];
	for (int i = 6; i < 78; i++)
		for (uint32_t b = word(dir, i); b && b < BLOCKS && budget-- > 0; b = word(b, 124)) {
			if (!hostName(b, name))
				continue;
			int isDir = word(b, 127) == 2;
			snprintf(path, sizeof path, "%s/%s", to, name);
			if (!isDir) {
				if (strlen(name) > 5 && !strcasecmp(name + strlen(name) - 5, ".info"))
					continue;	/* Workbench icons */
				strncat(path, songSuffix(b, name), sizeof path - strlen(path) - 1);
				writeFile(b, path);
				unpacked++;
			}
			else if (depth < 8) {
				mkdir(path, 0755);
				walk(b, path, depth + 1);
			}
		}
}

int main(int argc, char **argv) {
	if (argc != 3) {
		fprintf(stderr, "usage: unpack-disks <folder with .adf files> <folder to unpack into>\n");
		return 2;
	}
	DIR *d = opendir(argv[1]);
	for (struct dirent *e; d && (e = readdir(d));) {
		char image[4096], name[256], to[4096];
		struct stat st;
		size_t n = strlen(e->d_name);
		if (e->d_name[0] == '.' || n < 5 || n >= sizeof name || strcasecmp(e->d_name + n - 4, ".adf"))
			continue;
		snprintf(image, sizeof image, "%s/%s", argv[1], e->d_name);
		snprintf(name, sizeof name, "%.*s", (int)(n - 4), e->d_name);
		while ((n = strlen(name)) > 1 && (name[n - 1] == ' ' || name[n - 1] == '.'))
			name[n - 1] = 0;	/* exFAT doesn't keep these at the end */
		snprintf(to, sizeof to, "%s/%s", argv[2], name);
		if (stat(to, &st) == 0)
			continue;
		if (!loadDisk(image)) {
			printf("%s: not an AmigaDOS disk, skipped\n", e->d_name);
			continue;
		}
		budget = 20000;
		failed = unpacked = 0;
		mkdir(to, 0755);
		walk(ROOT, to, 0);
		if (!unpacked)
			rmdir(to);
		printf("%s: %d files%s\n", e->d_name, unpacked, failed ? ", some damaged" : "");
	}
	if (d)
		closedir(d);
	return 0;
}
