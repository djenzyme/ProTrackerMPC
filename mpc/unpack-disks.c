/*
 * unpack-disks <folder to unpack into> <folder with disk images>...
 *
 * Unpacks Amiga floppy images (.adf, .adz, .adf.gz, .dms) into folders of their own, named after the image:
 *   - AmigaDOS disks (OFS/FFS, also with a foreign boot sector or a few tracks missing): all files except icons;
 *   - other disks: ProTracker songs found anywhere on the disk.
 * ProTracker only lists files called mod.* or *.mod and the like, so songs with other names get an ending.
 * A folder with a .unpacked file in it is left alone. Prints one line per image; "NOT READABLE" where nothing was found.
 *
 * Part of ProTrackerMPC (from OctaMEDMPC), GPLv3 or later.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

long dms_read(const char *path, uint8_t *out, long max);

enum { BLOCK = 512, DD = 901120, HD = 1802240 };
static uint8_t disk[HD];
static uint32_t blocks, root;
static int oldFs, failed, budget, unpacked, songs, medSongs;

static uint32_t be(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t word(uint32_t block, int i) { return block < blocks ? be(disk + block * BLOCK + i * 4) : 0; }
static const uint8_t *dataAt(uint32_t block) { return disk + block * BLOCK + (oldFs ? 24 : 0); }

/* ---- songs ---- */

static int patternsIn(const uint8_t *order) {
	int n = 0;
	for (int i = 0; i < 128; i++) {
		if (order[i] > 99)
			return 0;
		if (order[i] >= n)
			n = order[i] + 1;
	}
	return n;
}

/* length of a 31-sample song starting at p, 0 = not one */
static uint32_t song31(const uint8_t *p, uint32_t left) {
	static const char *ids[] = { "M.K.", "M!K!", "FLT4", "4CHN", "N.T.", "M&K!", "FEST", "NSMS", "LARD", "PATT" };
	if (left < 1084 + 1024)
		return 0;
	int known = 0;
	for (size_t i = 0; i < sizeof ids / sizeof *ids; i++)
		known |= !memcmp(p + 1080, ids[i], 4);
	int patterns = known && p[950] >= 1 && p[950] <= 128 ? patternsIn(p + 952) : 0;
	if (!patterns)
		return 0;
	uint32_t size = 1084 + (uint32_t)patterns * 1024;
	for (int i = 0; i < 31; i++) {
		const uint8_t *s = p + 20 + i * 30;
		if (s[25] > 64)
			return 0;
		size += (uint32_t)(s[22] << 8 | s[23]) * 2;
	}
	return size;
}

/* 15-sample Soundtracker songs have no mark: everything has to fit */
static int isSong15(const uint8_t *p, uint32_t size) {
	if (size < 600 + 1024 || !p[470] || p[470] > 128 || p[471] > 220)
		return 0;
	int patterns = patternsIn(p + 472), used = 0;
	if (!patterns || patterns > 64)
		return 0;
	uint32_t want = 600 + (uint32_t)patterns * 1024;
	for (int i = 0; i < 15; i++) {
		const uint8_t *s = p + 20 + i * 30;
		uint32_t len = (uint32_t)(s[22] << 8 | s[23]) * 2;
		if (s[24] || s[25] > 64)
			return 0;
		for (int k = 0; k < 22 && s[k]; k++)
			if (s[k] < 32)
				return 0;
		used += len > 2;
		want += len;
	}
	return used && size + 512 >= want && size <= want + 4096;
}

static const char *songEnding(const uint8_t *p, uint32_t size, const char *name) {
	static const char *known[] = { "mod.", "stk.", "m15.", "nst.", "ust.", "pp.", "nt." };
	const char *ending = song31(p, size) ? ".mod" : isSong15(p, size) ? ".m15" : size > 2000 && !memcmp(p, "PP20", 4) ? ".pp" : "";
	size_t n = strlen(name);
	songs += *ending != 0;
	medSongs += size > 2000 && (!memcmp(p, "MMD", 3) || !memcmp(p, "MED\3", 4) || !memcmp(p, "MED\4", 4));
	for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
		size_t l = strlen(known[i]) - 1;
		if (!strncasecmp(name, known[i], l + 1) || (n > l && name[n - l - 1] == '.' && !strncasecmp(name + n - l, known[i], l)))
			return "";
	}
	return ending;
}

/* ---- AmigaDOS ---- */

static int isHeader(uint32_t b, uint32_t type) {
	if (b < 2 || b >= blocks || word(b, 0) != 2 || word(b, 127) != type)
		return 0;
	uint32_t sum = 0;
	for (int i = 0; i < 128; i++)
		sum += word(b, i);
	return sum == 0;
}

/* Amiga name (Latin-1) -> UTF-8 name that also works on exFAT; 0 = refuse */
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
	while (o > 1 && (out[o - 1] == ' ' || out[o - 1] == '.'))
		o--;	/* exFAT doesn't keep these at the end */
	out[o] = 0;
	return strcmp(out, ".") && strcmp(out, "..");
}

static void save(const char *path, const uint8_t *data, uint32_t size) {
	FILE *f = fopen(path, "wb");
	if (!f || fwrite(data, 1, size, f) != size || fclose(f)) {
		printf("  cannot write %s: %s\n", path, strerror(errno));
		failed = 1;
	}
}

static void readFile(uint32_t header, const char *path, const char *name) {
	uint32_t size = word(header, 81), got = 0, room = oldFs ? 488 : 512;
	uint8_t *data = size <= sizeof disk ? calloc(1, size + 1) : NULL;
	if (!data) {
		failed = 1;
		return;
	}
	for (uint32_t b = header; b && b < blocks && got < size && budget-- > 0; b = word(b, 126))
		for (uint32_t k = 0; k < word(b, 2) && k < 72 && got < size; k++) {
			uint32_t d = word(b, 77 - (int)k), n = size - got < room ? size - got : room;
			if (d >= 2 && d < blocks)
				memcpy(data + got, dataAt(d), n);
			else
				failed = 1;
			got += n;
		}
	if (got < size)
		failed = 1;	/* kept: what is there may still be useful */
	char to[4200];
	struct stat st;
	const char *ending = songEnding(data, size, name);
	snprintf(to, sizeof to, "%s%s", path, ending);
	if (*ending && stat(path, &st) == 0 && stat(to, &st) != 0)
		rename(path, to);	/* from an older version */
	if (stat(to, &st) != 0)
		save(to, data, size);
	unpacked++;
	free(data);
}

static void walk(uint32_t dir, const char *to, int depth) {
	char name[64], path[4096];
	for (int i = 6; i < 78; i++)
		for (uint32_t b = word(dir, i); b >= 2 && b < blocks && budget-- > 0; b = word(b, 124)) {
			int isDir = word(b, 127) == 2, isFile = word(b, 127) == 0xFFFFFFFDu;
			if ((!isDir && !isFile) || !hostName(b, name))
				continue;
			snprintf(path, sizeof path, "%s/%s", to, name);
			if (isDir && depth < 8) {
				mkdir(path, 0755);
				walk(b, path, depth + 1);
			} else if (isFile && !(strlen(name) > 5 && !strcasecmp(name + strlen(name) - 5, ".info")))
				readFile(b, path, name);
		}
}

/* old file system: every data block carries type 8 and its file's header number */
static int usesOldFs(uint32_t dir, int depth) {
	for (int i = 6; i < 78; i++)
		for (uint32_t b = word(dir, i); b >= 2 && b < blocks && budget-- > 0; b = word(b, 124)) {
			if (word(b, 127) == 2 && depth < 8) {
				int r = usesOldFs(b, depth + 1);
				if (r >= 0)
					return r;
			} else if (word(b, 127) == 0xFFFFFFFDu && word(b, 81)) {
				uint32_t d = word(b, 77);
				return word(d, 0) == 8 && word(d, 1) == b;
			}
		}
	return -1;
}

/* ---- images ---- */

static int hasEnding(const char *name, const char *ending) {
	size_t n = strlen(name), l = strlen(ending);
	return n > l && !strcasecmp(name + n - l, ending) ? (int)l : 0;
}

static int load(const char *path, int dms) {
	long n = 0;
	memset(disk, 0, sizeof disk);
	if (dms)
		n = dms_read(path, disk, sizeof disk);
	else {
		gzFile f = gzopen(path, "rb");	/* reads unpacked files as well */
		if (f) {
			n = gzread(f, disk, sizeof disk);
			gzclose(f);
		}
	}
	blocks = (n > DD + 200000 ? HD : DD) / BLOCK;
	root = blocks / 2;
	return n > 100000;
}

static void ripSongs(const char *to) {
	for (uint32_t at = 0; at + 1084 + 1024 < blocks * BLOCK; at += 2) {
		uint32_t size = song31(disk + at, blocks * BLOCK - at);
		if (!size || at + size > blocks * BLOCK)
			continue;
		char name[32], path[4200];
		int o = 0;
		for (int i = 0; i < 20 && disk[at + i]; i++)
			name[o++] = isalnum(disk[at + i]) || strchr(" -_.", disk[at + i]) ? (char)disk[at + i] : '_';
		while (o && name[o - 1] == ' ')
			o--;
		name[o] = 0;
		snprintf(path, sizeof path, "%s/%02d %s.mod", to, ++songs, o ? name : "song");
		save(path, disk + at, size);
		unpacked++;
		at += size - 2;
	}
}

int main(int argc, char **argv) {
	if (argc < 3) {
		fprintf(stderr, "usage: unpack-disks <folder to unpack into> <folder with disk images>...\n");
		return 2;
	}
	for (int a = 2; a < argc; a++) {
		struct dirent **list;
		int n = scandir(argv[a], &list, NULL, alphasort);
		for (int i = 0; i < n; i++) {
			const char *file = list[i]->d_name;
			char image[4096], name[256], to[4096], mark[4200], line[200] = "";
			int cut = hasEnding(file, ".adf.gz"), dms = hasEnding(file, ".dms");
			if (!cut) cut = hasEnding(file, ".adf");
			if (!cut) cut = hasEnding(file, ".adz");
			if (!cut) cut = dms;
			if (file[0] == '.' || !cut)
				continue;
			snprintf(image, sizeof image, "%s/%s", argv[a], file);
			snprintf(name, sizeof name, "%.*s", (int)strlen(file) - cut, file);
			for (size_t l; (l = strlen(name)) > 1 && (name[l - 1] == ' ' || name[l - 1] == '.');)
				name[l - 1] = 0;
			snprintf(to, sizeof to, "%s/%s", argv[1], name);
			snprintf(mark, sizeof mark, "%s/.unpacked", to);
			FILE *m = fopen(mark, "r");
			if (m) {
				if (!fgets(line, sizeof line, m))
					line[0] = 0;
				fclose(m);
			}
			if (!line[0]) {
				failed = unpacked = songs = medSongs = 0;
				if (load(image, dms)) {
					mkdir(to, 0755);
					int amigaDos = isHeader(root, 1);
					if (amigaDos) {
						budget = 20000;
						oldFs = usesOldFs(root, 0);
						if (oldFs < 0)
							oldFs = !(disk[3] & 1);
						budget = 20000;
						walk(root, to, 0);
					}
					if (!unpacked)
						ripSongs(to);
					if (unpacked)
						snprintf(line, sizeof line, "%d files, %d songs%s%s%s", unpacked, songs, amigaDos ? "" : " (not an AmigaDOS disk)", failed ? ", some damaged" : "",
							medSongs ? "; has OctaMED songs, which only OctaMED plays" : songs ? "" : "; for samples press LOAD SAMPLE in Disk Op");
					else
						rmdir(to);
				}
				if (unpacked && (m = fopen(mark, "w"))) {
					fputs(line, m);
					fclose(m);
				}
			}
			printf("%s: %s\n", file, line[0] ? line : "NOT READABLE (a game, a copy-protected or damaged disk, or its songs are packed)");
		}
	}
	return 0;
}
