/*
 * NPLL - Config file handling
 *
 * Copyright (C) 2026 Techflash
 */

#define MODULE "cfg"
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <npll/memtrain.h>
#include <npll/allocator.h>
#include <npll/block.h>
#include <npll/cache.h>
#include <npll/console.h>
#include <npll/config.h>
#include <npll/elf.h>
#include <npll/dol.h>
#include <npll/fs.h>
#include <npll/flipper/vi.h>
#include <npll/iostats.h>
#include <npll/log.h>
#include <npll/linux.h>
#include <npll/menu.h>
#include <npll/partition.h>
#include <npll/thread.h>
#include <npll/timer.h>
#include <npll/utils.h>
#include "wii/mini_ipc.h"

#ifndef EMBEDDED
/*
 * menuEntry->data[] layout:
 *   Gumboot entries:
 *     [0] partition *  [1] filesystem *  [2] path (malloc'd)  [7] kind
 *   NPLL entries:
 *     [0] struct npllEntry * (malloc'd)                       [7] kind
 */
#define DATA_IDX_GB_PART 0
#define DATA_IDX_GB_FS   1
#define DATA_IDX_GB_PATH 2
#define DATA_IDX_NPLL    0
#define DATA_IDX_KIND    7

enum entryKind {
	KIND_GUMBOOT = 1,
	KIND_NPLL    = 2
};
#endif

enum npllType {
	NPLL_TYPE_NONE = 0,
	NPLL_TYPE_LINUX,
	NPLL_TYPE_GENERIC,
	NPLL_TYPE_GENERIC_DOL,
	NPLL_TYPE_CHANNEL
};

#define NPLL_MOD_IOS               BIT(0)
#define NPLL_MOD_MINI_SD           BIT(1)
#define NPLL_MOD_DKP_CMDLINE       BIT(2)
#define NPLL_MOD_LINUX_LDR_CMDLINE BIT(3)

#define NPLL_INCLUDE_MAX_DEPTH 8
#define NPLL_CFG_VERSION       "1"

struct npllOrigin {
	struct partition *part;
	struct filesystem *fs;
};

struct npllEntry {
	char *id;
	char *name;
	enum npllType type;
	u32 mods;

	char *execPath;
	char *initrdPath;
	char *dtbPath;
	char *cmdline;

	u32 ios;
	u32 titleidHi, titleidLo;

	bool seenIOSKey;

	/* `platforms` listed the current console */
	bool platformMatch;

	/* origin: needed for `self:` path resolution at load time */
	struct npllOrigin execOrigin;
	struct npllOrigin initrdOrigin;
	struct npllOrigin dtbOrigin;
};

#ifndef EMBEDDED
/*
 * Each global is locked only after a successfully parsed file sets it
 */
static u32 globalsSet;
static char *pendingDefaultId;

/*
 * Shared helpers
 */

static void ensureEntryCapacity(struct menuEntry **entries, uint *capacity, uint numEntries, uint needed) {
	struct menuEntry *newEntries;
	uint newCapacity;

	if (*capacity >= needed)
		return;

	newCapacity = *capacity ? *capacity : 8;
	while (newCapacity < needed)
		newCapacity *= 2;

	newEntries = malloc(sizeof(struct menuEntry) * newCapacity);
	if (*entries) {
		memcpy(newEntries, *entries, sizeof(struct menuEntry) * numEntries);
		free(*entries);
	}

	*entries = newEntries;
	*capacity = newCapacity;
}

void C_FreeEntryData(struct menuEntry *entry) {
	struct npllEntry *ne;

	switch ((enum entryKind)entry->data[DATA_IDX_KIND]) {
	case KIND_GUMBOOT:
		free((void *)entry->data[DATA_IDX_GB_PATH]);
		break;

	case KIND_NPLL:
		ne = (struct npllEntry *)entry->data[DATA_IDX_NPLL];
		if (!ne)
			break;

		free(ne->id);
		free(ne->name);
		free(ne->execPath);
		free(ne->initrdPath);
		free(ne->dtbPath);
		free(ne->cmdline);
		free(ne);
		break;

	default:
		break;
	}
}

/*
 * Gumboot parser (legacy format)
 */

static void gumbootSelectedCB(struct menuEntry *entry) {
	struct partition *part;
	struct filesystem *fs;
	char *path;
	int fd, ret;

	part = (struct partition *)entry->data[DATA_IDX_GB_PART];
	fs = (struct filesystem *)entry->data[DATA_IDX_GB_FS];
	path = (char *)entry->data[DATA_IDX_GB_PATH];

	if (FS_MountedPartition != part || FS_Mounted != fs) {
		ret = FS_Mount(fs, part);
		if (ret != 0) {
			log_printf(LOG_ERROR, "FS_Mount failed: %d\r\n", ret);
			return;
		}
	}

	fd = FS_Open(path);
	if (fd < 0) {
		log_printf(LOG_ERROR, "FS_Open failed: %d\r\n", fd);
		return;
	}

	ret = ELF_LoadFile(fd); /* does not return on success */
	log_printf(LOG_ERROR, "ELF_LoadFile failed: %d\r\n", ret);
}

#define FINALIZE_GB_ENTRY() \
	if (titleCur != 0 && pathCur != 0) {								\
		ensureEntryCapacity(&entries, &entryCapacity, (uint)numEntries, (uint)numEntries + 1);	\
		memset(&entries[numEntries], 0, sizeof(struct menuEntry));				\
		strcpy(entries[numEntries].name, entryTitle);						\
		entries[numEntries].selected = gumbootSelectedCB;					\
		entries[numEntries].data[DATA_IDX_GB_PART] = (u32)(uintptr_t)FS_MountedPartition;			\
		entries[numEntries].data[DATA_IDX_GB_FS] = (u32)(uintptr_t)FS_Mounted;				\
		entries[numEntries].data[DATA_IDX_GB_PATH] = (u32)(uintptr_t)malloc(strlen(entryPath) + 1);	\
		entries[numEntries].data[DATA_IDX_KIND] = KIND_GUMBOOT;					\
		strcpy((char *)entries[numEntries].data[DATA_IDX_GB_PATH], entryPath);			\
		numEntries++;										\
		memset(entryPath, 0, sizeof(entryPath));						\
		memset(entryTitle, 0, sizeof(entryTitle));						\
		titleCur = pathCur = 0;									\
	}												\
	isInEntry = false;

static int gumbootProbe(struct menuEntry **entriesOut, int *timeoutOut, uint *defaultOut, u32 *globalsOut) {
	int fd;
	ssize_t size, ret;
	uint lineNum = 1, titleCur = 0, pathCur = 0, numEntries = 0;
	uint entryCapacity = 0;
	char *file, *curLine, *cur, *end, entryTitle[64], entryPath[128];
	bool skipToEndOfLine = false, isInEntry = false, isInTitle = false, isInPath = false;
	struct menuEntry *entries = NULL;

	fd = FS_Open("gumboot/gumboot.lst");
	if (fd < 0)
		return 0; /* absent is fine */

	size = FS_GetSize(fd);
	if (size <= 0) {
		log_printf(LOG_ERROR, "FS_GetSize on gumboot/gumboot.lst failed: %zd\r\n", size);
		FS_Close(fd);
		return -1;
	}

	file = malloc((size_t)size + 1);
	ret = FS_Read(fd, file, (size_t)size);
	if (ret != size) {
		log_printf(LOG_ERROR, "FS_Read on gumboot/gumboot.lst failed: %zd\r\n", ret);
		free(file);
		FS_Close(fd);
		return -1;
	}
	file[size] = '\0';
	FS_Close(fd);

	cur = curLine = file;
	end = file + size;
	memset(entryTitle, 0, sizeof(entryTitle));
	memset(entryPath, 0, sizeof(entryPath));

	while (cur != end) {
		if (cur == curLine && *curLine != '\t' && isInEntry) {
			FINALIZE_GB_ENTRY()
		}
		if (*cur == '\r' || *cur == '\n') {
			curLine = cur + 1;
			if (*cur == '\n')
				lineNum++;
			skipToEndOfLine = false;
			isInTitle = false;
			isInPath = false;
			goto cont;
		}
		else if (skipToEndOfLine)
			goto cont;
		else if (*curLine == '#') {
			skipToEndOfLine = true;
			goto cont;
		}
		else if (isInTitle) {
			if (titleCur >= sizeof(entryTitle) - 1)
				goto cont;
			entryTitle[titleCur++] = *cur;
			goto cont;
		}
		else if (isInPath) {
			if (pathCur >= sizeof(entryPath) - 1)
				goto cont;
			entryPath[pathCur++] = *cur;
			goto cont;
		}

		else if (!isInEntry && !memcmp(curLine, "video ", 6)) {
			log_puts(LOG_WARNING, "skipping unsupported directive \"video\"");
			skipToEndOfLine = true;
			cur += 6;
			continue;
		}
		else if (!isInEntry && !memcmp(curLine, "color ", 6)) {
			log_puts(LOG_WARNING, "skipping unsupported directive \"color\"");
			skipToEndOfLine = true;
			cur += 6;
			continue;
		}
		else if (!isInEntry && !memcmp(curLine, "timeout ", 8)) {
			if (timeoutOut)
				*timeoutOut = (int)strtol(curLine + 8, NULL, 10);
			*globalsOut |= CONFIG_GLOBAL_TIMEOUT;
			skipToEndOfLine = true;
			cur += 8;
			continue;
		}
		else if (!isInEntry && !memcmp(curLine, "default ", 8)) {
			if (defaultOut)
				*defaultOut = (uint)strtoul(curLine + 8, NULL, 10);
			*globalsOut |= CONFIG_GLOBAL_DEFAULT;
			skipToEndOfLine = true;
			cur += 8;
			continue;
		}

		else if (!isInEntry && !memcmp(curLine, "title ", 6)) {
			isInTitle = true;
			isInEntry = true;
			titleCur = 0;
			cur += 5;
			goto cont;
		}
		else if (isInEntry && !memcmp(curLine, "\troot ", 6)) {
			cur += 6;
			if (!memcmp(cur, "(sd0,0)", 7))
				cur += 7;
			if (*cur == '\r' || *cur == '\n')
				continue;
			else if (*cur != '/') {
				log_printf(LOG_WARNING, "Garbage 'root' directive @ line %d:%d (offset %d)\r\n", lineNum, (int)((uintptr_t)cur - (uintptr_t)curLine), (int)((uintptr_t)cur - (uintptr_t)file));
				while (numEntries)
					free((char *)entries[--numEntries].data[DATA_IDX_GB_PATH]);
				free(entries);
				free(file);
				return -1;
			}
			isInPath = true;
			goto cont;
		}
		else if (isInEntry && !memcmp(curLine, "\tkernel ", 8)) {
			cur += 8;
			if (*cur != '/') {
				log_printf(LOG_WARNING, "Garbage 'kernel' directive @ line %d:%d (offset %d)\r\n", lineNum, (int)((uintptr_t)cur - (uintptr_t)curLine), (int)((uintptr_t)cur - (uintptr_t)file));
				while (numEntries)
					free((char *)entries[--numEntries].data[DATA_IDX_GB_PATH]);
				free(entries);
				free(file);
				return -1;
			}
			isInPath = true;
			if (!pathCur)
				cur++;
			continue;
		}
		else if (isInEntry && !memcmp(curLine, "\tbrowse", 7)) {
			log_puts(LOG_WARNING, "skipping unsupported directive \"browse\"");
			skipToEndOfLine = true;
			cur += 7;
			continue;
		}
		else if (isInEntry && !memcmp(curLine, "\treboot", 7)) {
			log_puts(LOG_WARNING, "skipping unsupported directive \"reboot\"");
			skipToEndOfLine = true;
			cur += 7;
			continue;
		}
		else if (isInEntry && !memcmp(curLine, "\tpoweroff", 9)) {
			log_puts(LOG_WARNING, "skipping unsupported directive \"poweroff\"");
			skipToEndOfLine = true;
			cur += 9;
			continue;
		}
		else {
			log_printf(LOG_WARNING, "Garbage in config file @ line %d:%d (offset %d)\r\n", lineNum, (int)((uintptr_t)cur - (uintptr_t)curLine), (int)((uintptr_t)cur - (uintptr_t)file));
			while (numEntries)
				free((char *)entries[--numEntries].data[DATA_IDX_GB_PATH]);
			free(entries);
			free(file);
			return -1;
		}

	cont:
		cur++;
	}

	if (isInEntry) {
		FINALIZE_GB_ENTRY();
	}

	*entriesOut = numEntries ? entries : NULL;
	free(file);
	if (!numEntries)
		free(entries);
	return (int)numEntries;
}

#endif /* !EMBEDDED */

/*
 * NPLL parser
 */

static const char *curPlatformName(void) {
	switch (H_ConsoleInfo.hwCfg) {
	case CONSOLE_TYPE_GAMECUBE: return "gamecube";
	case CONSOLE_TYPE_WII:      return "wii";
	case CONSOLE_TYPE_WII_U:    return "wiiu";
	}

	return "unknown";
}

static bool isPlatToken(const char *s, size_t len) {
	return (len == 3 && !memcmp(s, "wii", 3))
		|| (len == 4 && !memcmp(s, "wiiu", 4))
		|| (len == 8 && !memcmp(s, "gamecube", 8));
}

/*
 * Check if `key` matches `base` or `base_<curplat>`.
 * Returns:
 *   1  : matched current platform (or base with no suffix at all if perPlat==false)
 *   0  : matched a non-current platform suffix (caller should ignore silently)
 *  -1  : did not match this base key
 */
static int matchPlatKey(const char *key, const char *base, bool perPlat) {
	size_t bl = strlen(base);
	size_t kl = strlen(key);
	const char *suf, *cp;
	size_t sl;

	if (!perPlat)
		return strcmp(key, base) == 0 ? 1 : -1;

	if (kl <= bl + 1 || memcmp(key, base, bl) != 0 || key[bl] != '_')
		return -1;

	suf = key + bl + 1;
	sl = kl - bl - 1;
	if (!isPlatToken(suf, sl))
		return -1;

	cp = curPlatformName();
	if (sl == strlen(cp) && !memcmp(suf, cp, sl))
		return 1;

	return 0;
}

/* "medium[,pN]:path", path doesn't start with '/' and is non-empty. */
static bool pathSyntaxOk(const char *p) {
	const char *colon, *comma, *q;

	if (!p || !*p)
		return false;

	colon = strchr(p, ':');
	if (!colon || colon == p || colon[1] == '\0' || colon[1] == '/')
		return false;

	comma = strchr(p, ',');
	if (comma && comma < colon) {
		if (comma == p || comma[1] != 'p')
			return false;

		q = comma + 2;
		if (q >= colon || !isdigit((u8)*q))
			return false;

		while (q < colon) {
			if (!isdigit((u8)*q))
				return false;
			q++;
		}
	}

	return true;
}

#define TOK_EQ(tok, tl, s) ((tl) == sizeof(s) - 1 && !memcmp((tok), (s), (tl)))

/* Parse type_X value into entry. Returns 0 on success, -1 on error. */
static int parseTypeValue(struct npllEntry *e, const char *val) {
	const char *p = val, *tok;
	size_t tl;
	bool primarySet = false;

	while (*p) {
		tok = p;
		while (*p && *p != ',') p++;
		tl = (size_t)(p - tok);
		if (*p == ',') p++;
		if (!tl)
			continue;

		if (TOK_EQ(tok, tl, "linux")) {
			if (primarySet) goto multi;
			e->type = NPLL_TYPE_LINUX;
			primarySet = true;
		}
		else if (TOK_EQ(tok, tl, "generic")) {
			if (primarySet) goto multi;
			e->type = NPLL_TYPE_GENERIC;
			primarySet = true;
		}
		else if (TOK_EQ(tok, tl, "generic_dol")) {
			if (primarySet) goto multi;
			e->type = NPLL_TYPE_GENERIC_DOL;
			primarySet = true;
		}
		else if (TOK_EQ(tok, tl, "channel")) {
			if (primarySet) goto multi;
			e->type = NPLL_TYPE_CHANNEL;
			e->mods |= NPLL_MOD_IOS;	/* channel implies ios */
			primarySet = true;
		}
		else if (TOK_EQ(tok, tl, "ios"))
			e->mods |= NPLL_MOD_IOS;
		else if (TOK_EQ(tok, tl, "minisd"))
			e->mods |= NPLL_MOD_MINI_SD;
		else if (TOK_EQ(tok, tl, "dkp_cmdline"))
			e->mods |= NPLL_MOD_DKP_CMDLINE;
		else if (TOK_EQ(tok, tl, "linux_loader_cmdline"))
			e->mods |= NPLL_MOD_LINUX_LDR_CMDLINE;
		else {
			log_printf(LOG_WARNING, "unknown type token in '%s'\r\n", val);
			return -1;
		}
	}

	return primarySet ? 0 : -1;

multi:
	log_printf(LOG_WARNING, "multiple primary types in '%s'\r\n", val);
	return -1;
}

/*
 * Parse `platforms` value; set entry->platformMatch if current platform appears.
 * Returns true if at least one valid token was present.
 */
static bool parsePlatformsValue(struct npllEntry *e, const char *val) {
	const char *p = val, *tok;
	size_t tl;
	bool anyValid = false;
	const char *cp = curPlatformName();
	size_t cpl = strlen(cp);

	while (*p) {
		tok = p;
		while (*p && *p != ',') p++;
		tl = (size_t)(p - tok);
		if (*p == ',') p++;
		if (!tl)
			continue;

		if (isPlatToken(tok, tl)) {
			anyValid = true;
			if (tl == cpl && !memcmp(tok, cp, tl))
				e->platformMatch = true;
		}
		else
			log_printf(LOG_WARNING, "unknown platform token in '%s'\r\n", val);
	}

	return anyValid;
}

/* Parse "00000001,00000002" titleid form. */
static int parseTitleid(struct npllEntry *e, const char *val) {
	const char *comma = strchr(val, ',');
	char *endp;

	if (!comma)
		return -1;

	e->titleidHi = (u32)strtoul(val, &endp, 16);
	if (endp != comma)
		return -1;

	e->titleidLo = (u32)strtoul(comma + 1, &endp, 16);
	if (*endp != '\0')
		return -1;

	return 0;
}

static void freeNPLLEntry(struct npllEntry *e) {
	if (!e)
		return;

	free(e->id);
	free(e->name);
	free(e->execPath);
	free(e->initrdPath);
	free(e->dtbPath);
	free(e->cmdline);
	free(e);
}

static bool idExists(struct npllEntry **arr, uint n, const char *id) {
	uint i;

	for (i = 0; i < n; i++) {
		if (arr[i]->id && !strcmp(arr[i]->id, id))
			return true;
	}

	return false;
}

/* Validate a fully-parsed entry. Returns true if it should be kept. */
static bool validateNPLLEntry(struct npllEntry *e) {
	bool needsExec = false;

	if (!e->id || !e->name) {
		log_printf(LOG_WARNING, "entry missing id or name; dropping\r\n");
		return false;
	}

	/* silently skip entries not for this platform */
	if (!e->platformMatch)
		return false;

	if (e->type == NPLL_TYPE_NONE) {
		log_printf(LOG_WARNING, "entry '%s' has no usable type_%s; dropping\r\n", e->id, curPlatformName());
		return false;
	}

	/* modifier-platform restrictions */
	if ((e->mods & NPLL_MOD_IOS) && H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII && e->type != NPLL_TYPE_CHANNEL) {
		log_printf(LOG_WARNING, "entry '%s' uses 'ios' modifier outside Wii; dropping\r\n", e->id);
		return false;
	}
	if ((e->mods & NPLL_MOD_MINI_SD) && H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII) {
		log_printf(LOG_WARNING, "entry '%s' uses 'minisd' modifier outside Wii; dropping\r\n", e->id);
		return false;
	}

	/* reloading IOS replaces MINI, so 'minisd' (which asks MINI for things) cannot coexist with 'ios' */
	if ((e->mods & NPLL_MOD_IOS) && (e->mods & NPLL_MOD_MINI_SD)) {
		log_printf(LOG_WARNING, "entry '%s' uses both 'ios' and 'minisd' modifiers (mutually exclusive); dropping\r\n", e->id);
		return false;
	}

	switch (e->type) {
	case NPLL_TYPE_LINUX:
	case NPLL_TYPE_GENERIC:
	case NPLL_TYPE_GENERIC_DOL:
		needsExec = true;
		break;

	case NPLL_TYPE_CHANNEL:
		if (!e->titleidHi && !e->titleidLo) {
			log_printf(LOG_WARNING, "channel entry '%s' missing titleid; dropping\r\n", e->id);
			return false;
		}
		break;

	default:
		return false;
	}

	if (needsExec) {
		if (!e->execPath) {
			log_printf(LOG_WARNING, "entry '%s' missing exec_%s; dropping\r\n", e->id, curPlatformName());
			return false;
		}
		if (!pathSyntaxOk(e->execPath)) {
			log_printf(LOG_WARNING, "entry '%s' has bad exec path '%s'; dropping\r\n", e->id, e->execPath);
			return false;
		}
	}

	if (e->type == NPLL_TYPE_LINUX) {
		if (e->initrdPath && !pathSyntaxOk(e->initrdPath)) {
			log_printf(LOG_WARNING, "entry '%s' has bad initrd path; dropping\r\n", e->id);
			return false;
		}
		if (e->dtbPath && !pathSyntaxOk(e->dtbPath)) {
			log_printf(LOG_WARNING, "entry '%s' has bad dtb path; dropping\r\n", e->id);
			return false;
		}
		if (e->cmdline && !e->dtbPath && !(e->mods & (NPLL_MOD_DKP_CMDLINE | NPLL_MOD_LINUX_LDR_CMDLINE))) {
			log_printf(LOG_WARNING, "entry '%s' has cmdline but no dtb and no cmdline modifier; dropping\r\n", e->id);
			return false;
		}
	}

	if (e->mods & NPLL_MOD_IOS) {
		if (!e->seenIOSKey && e->type != NPLL_TYPE_CHANNEL) {
			log_printf(LOG_WARNING, "entry '%s' uses 'ios' modifier but missing 'ios' key; dropping\r\n", e->id);
			return false;
		}
	}
	return true;
}

/* Parsing context, shared across recursive include calls. */
struct npllCtx {
	struct npllEntry **entries;
	uint numEntries;
	uint entryCap;

	bool sawCfgVersion;
	bool aborted;

	int timeout;
	bool hasTimeout;
	char *defaultId;
	enum viMode viMode;
	bool hasVIMode;

	struct npllEntry *cur;

	/* origin info (for `self:` snapshots) */
	struct partition *srcPart;
	struct filesystem *srcFs;

	int depth;
	struct {
		struct partition *part;
		struct filesystem *fs;
		const char *path;
	} includeStack[NPLL_INCLUDE_MAX_DEPTH + 1];
};

static void ensureNPLLCapacity(struct npllCtx *ctx, uint needed) {
	struct npllEntry **na;
	uint nc;

	if (ctx->entryCap >= needed)
		return;

	nc = ctx->entryCap ? ctx->entryCap : 4;
	while (nc < needed)
		nc *= 2;

	na = malloc(sizeof(*na) * nc);
	if (ctx->entries) {
		memcpy(na, ctx->entries, sizeof(*na) * ctx->numEntries);
		free(ctx->entries);
	}

	ctx->entries = na;
	ctx->entryCap = nc;
}

static void finalizeCurEntry(struct npllCtx *ctx) {
	if (!ctx->cur)
		return;

	if (idExists(ctx->entries, ctx->numEntries, ctx->cur->id)) {
		log_printf(LOG_WARNING, "duplicate entry id '%s'; keeping first\r\n", ctx->cur->id);
		freeNPLLEntry(ctx->cur);
	}
	else if (validateNPLLEntry(ctx->cur)) {
		ensureNPLLCapacity(ctx, ctx->numEntries + 1);
		ctx->entries[ctx->numEntries++] = ctx->cur;
	}
	else
		freeNPLLEntry(ctx->cur);

	ctx->cur = NULL;
}

static void assignStr(char **slot, const char *val) {
	free(*slot);
	*slot = strdup(val);
}

static void handleEntryKey(struct npllCtx *ctx, char *key, char *val) {
	struct npllEntry *e = ctx->cur;
	int r;

	if (!e) {
		log_printf(LOG_WARNING, "indented key '%s' outside an entry; ignoring\r\n", key);
		return;
	}

	if (!strcmp(key, "name")) {
		assignStr(&e->name, val);
		return;
	}
	if (!strcmp(key, "platforms")) {
		if (!parsePlatformsValue(e, val))
			log_printf(LOG_WARNING, "entry '%s' has no valid platform tokens\r\n", e->id ? e->id : "?");
		return;
	}
	if (!strcmp(key, "titleid")) {
		if (parseTitleid(e, val) != 0)
			log_printf(LOG_WARNING, "bad titleid '%s'\r\n", val);
		return;
	}
	if (!strcmp(key, "ios")) {
		e->ios = (u32)strtoul(val, NULL, 10);
		e->seenIOSKey = true;
		return;
	}

	/* per-platform keys */
	r = matchPlatKey(key, "type", true);
	if (r == 1) {
		if (parseTypeValue(e, val) != 0)
			e->type = NPLL_TYPE_NONE;
		return;
	}
	if (r == 0) return;

	r = matchPlatKey(key, "exec", true);
	if (r == 1) {
		assignStr(&e->execPath, val);
		e->execOrigin.part = ctx->srcPart;
		e->execOrigin.fs = ctx->srcFs;
		return;
	}
	if (r == 0) return;

	r = matchPlatKey(key, "initrd", true);
	if (r == 1) {
		assignStr(&e->initrdPath, val);
		e->initrdOrigin.part = ctx->srcPart;
		e->initrdOrigin.fs = ctx->srcFs;
		return;
	}
	if (r == 0) return;

	r = matchPlatKey(key, "dtb", true);
	if (r == 1) {
		assignStr(&e->dtbPath, val);
		e->dtbOrigin.part = ctx->srcPart;
		e->dtbOrigin.fs = ctx->srcFs;
		return;
	}
	if (r == 0) return;

	r = matchPlatKey(key, "cmdline", true);
	if (r == 1) { assignStr(&e->cmdline, val); return; }
	if (r == 0) return;

	log_printf(LOG_WARNING, "unknown entry key '%s'; ignoring\r\n", key);
}

static void handleGlobalKey(struct npllCtx *ctx, char *key, char *val) {
	static const struct {
		const char *name;
		enum viMode mode;
	} viModes[] = {
		{ "ntsc-480i", VI_MODE_640X480_NTSC_INT },
		{ "ntsc-480p", VI_MODE_640X480_NTSC_PROG },
		{ "pal50-576i", VI_MODE_640X576_PAL50_INT },
		{ "pal60-480i", VI_MODE_640X480_PAL60_INT },
		{ "pal60-480p", VI_MODE_640X480_PAL60_PROG },
	};
	uint i;

	/* cfg_version may legally appear in an included file; just ignored here. */
	if (!strcmp(key, "cfg_version"))
		return;

	if (!strcmp(key, "default")) {
		if (!ctx->defaultId)
			ctx->defaultId = strdup(val);
		return;
	}

	if (!strcmp(key, "timeout")) {
		ctx->timeout = (int)strtol(val, NULL, 10);
		ctx->hasTimeout = true;
		return;
	}

	if (!strcmp(key, "vi_mode")) {
		for (i = 0; i < sizeof(viModes) / sizeof(viModes[0]); i++) {
			if (!strcmp(val, viModes[i].name)) {
				ctx->viMode = viModes[i].mode;
				ctx->hasVIMode = true;
				return;
			}
		}
		log_printf(LOG_WARNING, "unknown vi_mode '%s'; ignoring\r\n", val);
		return;
	}

	log_printf(LOG_WARNING, "unknown global key '%s'; ignoring\r\n", key);
}

/* Forward decl: parseFile may include other files. */
static void parseFile(struct npllCtx *ctx, char *buf, struct partition *part, struct filesystem *fs, const char *displayPath);

/*
 * Path resolution: aliases and block-device lookup
 */

struct mediumAlias {
	const char *alias;
	const char *target;
	u32 consoleMask;	/* bitmask of (1 << consoleType) */
};

static const struct mediumAlias mediumAliases[] = {
	{ "dvd",  "di",     BIT(CONSOLE_TYPE_GAMECUBE) | BIT(CONSOLE_TYPE_WII) },
	{ "emmc", "sdhci2", BIT(CONSOLE_TYPE_WII_U) },
	{ "sd",   "sdhci0", BIT(CONSOLE_TYPE_WII)      | BIT(CONSOLE_TYPE_WII_U) },
};

/*
 * Resolve a medium alias to a real block device name, honoring the current
 * console type.  Returns NULL if the input is not an alias.
 */
static const char *resolveMediumAlias(const char *medium, size_t medLen) {
	uint i;

	/* `nand` is special: maps to a different bdev per console */
	if (medLen == 4 && !memcmp(medium, "nand", 4)) {
		if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII)
			return "nand0";
		if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U)
			return "nand1";
		return NULL;
	}

	for (i = 0; i < sizeof(mediumAliases) / sizeof(mediumAliases[0]); i++) {
		const struct mediumAlias *a = &mediumAliases[i];

		if (strlen(a->alias) != medLen)
			continue;
		if (memcmp(a->alias, medium, medLen) != 0)
			continue;
		if (!(a->consoleMask & BIT(H_ConsoleInfo.hwCfg)))
			continue;
		return a->target;
	}

	return NULL;
}

static struct blockDevice *findBdevByName(const char *name, size_t nameLen) {
	uint i;

	for (i = 0; i < B_NumDevices; i++) {
		struct blockDevice *bd = B_Devices[i];

		if (!bd)
			continue;
		if (strlen(bd->name) != nameLen)
			continue;
		if (memcmp(bd->name, name, nameLen) != 0)
			continue;
		return bd;
	}

	return NULL;
}

static int resolvePath(const char *spec, struct partition *originPart, struct filesystem *originFs, struct partition **partOut, struct filesystem **fsOut, const char **subPathOut) {
	const char *colon, *comma, *bdName;
	size_t medLen, bdLen;
	struct blockDevice *bdev;
	struct partition *part;
	struct filesystem *fs;
	char *endp;
	uint partIdx;

	if (!spec || !*spec || !partOut || !fsOut || !subPathOut)
		return -1;

	colon = strchr(spec, ':');
	if (!colon || colon == spec || colon[1] == '\0' || colon[1] == '/')
		return -1;

	comma = strchr(spec, ',');
	if (comma && comma > colon)
		comma = NULL;

	medLen = (size_t)((comma ? comma : colon) - spec);

	/* `self`: no partition number permitted; falls back to caller-provided origin */
	if (medLen == 4 && !memcmp(spec, "self", 4)) {
		if (comma)
			return -1;
		if (!originPart || !originFs)
			return -1;

		*partOut = originPart;
		*fsOut = originFs;
		*subPathOut = colon + 1;
		return 0;
	}

	/* try an alias first; fall back to treating the medium as a literal bdev name */
	bdName = resolveMediumAlias(spec, medLen);
	if (bdName)
		bdLen = strlen(bdName);
	else {
		bdName = spec;
		bdLen = medLen;
	}

	bdev = findBdevByName(bdName, bdLen);
	if (!bdev)
		return -1;

	/* partition index: 1-indexed in spec, 0-indexed in storage */
	if (comma) {
		if (comma[1] != 'p')
			return -1;

		partIdx = (uint)strtoul(comma + 2, &endp, 10);
		if (endp != colon || partIdx == 0 || partIdx > bdev->numPartitions)
			return -1;

		part = bdev->partitions[partIdx - 1];
	}
	else {
		/* no partition number: per spec, "full disk" -- in this impl, partitions[0] */
		if (bdev->numPartitions == 0)
			return -1;
		part = bdev->partitions[0];
	}

	if (!part)
		return -1;

	fs = FS_Probe(part);
	if (!fs)
		return -1;

	*partOut = part;
	*fsOut = fs;
	*subPathOut = colon + 1;
	return 0;
}

static void doInclude(struct npllCtx *ctx, const char *spec) {
	const char *path;
	char *buf;
	int fd, i, ret;
	ssize_t got, size;
	struct partition *part, *savedPart = FS_MountedPartition;
	struct filesystem *fs, *savedFs = FS_Mounted;

	if (ctx->depth >= NPLL_INCLUDE_MAX_DEPTH) {
		log_printf(LOG_WARNING, "@include depth limit reached at '%s'; skipping\r\n", spec);
		return;
	}

	if (!pathSyntaxOk(spec)) {
		log_printf(LOG_WARNING, "bad @include path '%s'; skipping\r\n", spec);
		return;
	}

	if (resolvePath(spec, ctx->srcPart, ctx->srcFs, &part, &fs, &path) != 0) {
		log_printf(LOG_WARNING, "@include '%s' could not be resolved; skipping\r\n", spec);
		return;
	}

	for (i = 0; i <= ctx->depth; i++) {
		if (ctx->includeStack[i].part == part && ctx->includeStack[i].fs == fs &&
		    !strcmp(ctx->includeStack[i].path, path)) {
			log_printf(LOG_WARNING, "recursive @include of '%s'; skipping\r\n", spec);
			return;
		}
	}

	if (FS_MountedPartition != part || FS_Mounted != fs) {
		ret = FS_Mount(fs, part);
		if (ret != 0) {
			log_printf(LOG_WARNING, "@include '%s' could not be mounted (%d); skipping\r\n", spec, ret);
			goto restore;
		}
	}

	fd = FS_Open(path);
	if (fd < 0) {
		log_printf(LOG_WARNING, "@include '%s' could not be opened (%d); skipping\r\n", spec, fd);
		goto restore;
	}

	size = FS_GetSize(fd);
	if (size <= 0) {
		log_printf(LOG_WARNING, "@include '%s' has bad size %zd; skipping\r\n", spec, size);
		FS_Close(fd);
		goto restore;
	}

	buf = malloc((size_t)size + 1);
	got = FS_Read(fd, buf, (size_t)size);
	FS_Close(fd);

	if (got != size) {
		log_printf(LOG_WARNING, "@include '%s' short read (%d); skipping\r\n", spec, (int)got);
		free(buf);
		goto restore;
	}
	buf[size] = '\0';

	ctx->depth++;
	parseFile(ctx, buf, part, fs, path);
	ctx->depth--;

	free(buf);

restore:
	if (FS_MountedPartition != savedPart || FS_Mounted != savedFs) {
		if (savedFs) {
			ret = FS_Mount(savedFs, savedPart);
			if (ret != 0) {
				log_printf(LOG_WARNING, "restoring filesystem after @include '%s' failed (%d); aborting\r\n", spec, ret);
				ctx->aborted = true;
			}
		}
		else
			FS_Unmount();
	}
}

static void parseFile(struct npllCtx *ctx, char *buf, struct partition *part, struct filesystem *fs, const char *displayPath) {
	char *line, *eol, *eq, *rb, *p = buf;
	uint lineNum = 0;
	bool indented, firstMeaningful = (ctx->depth == 0) && !ctx->sawCfgVersion;
	size_t llen;
	struct partition *savedPart = ctx->srcPart;
	struct filesystem *savedFs = ctx->srcFs;

	ctx->srcPart = part;
	ctx->srcFs = fs;
	ctx->includeStack[ctx->depth].part = part;
	ctx->includeStack[ctx->depth].fs = fs;
	ctx->includeStack[ctx->depth].path = displayPath;

	while (*p && !ctx->aborted) {
		line = p;
		eol = p;
		while (*eol && *eol != '\n') eol++;
		if (*eol == '\n') {
			*eol = '\0';
			p = eol + 1;
		}
		else
			p = eol;
		lineNum++;

		llen = strlen(line);
		if (llen && line[llen - 1] == '\r') {
			line[llen - 1] = '\0';
			llen--;
		}

		/* empty lines */
		if (llen == 0)
			continue;

		/* comments (with optional leading indent) */
		if (line[0] == '#' || (line[0] == '\t' && line[1] == '#'))
			continue;

		/* cfg_version must be very first meaningful line of top-level file */
		if (firstMeaningful) {
			firstMeaningful = false;
			if (memcmp(line, "cfg_version=", 12) != 0) {
				log_printf(LOG_ERROR, "%s: missing cfg_version on first line; aborting\r\n", displayPath);
				ctx->aborted = true;
				break;
			}
			if (strcmp(line + 12, NPLL_CFG_VERSION) != 0) {
				log_printf(LOG_ERROR, "%s: cfg_version '%s' unsupported (want %s); aborting\r\n", displayPath, line + 12, NPLL_CFG_VERSION);
				ctx->aborted = true;
				break;
			}
			ctx->sawCfgVersion = true;
			continue;
		}

		/* @include */
		if (!memcmp(line, "@include ", 9)) {
			doInclude(ctx, line + 9);
			continue;
		}

		/* entry header: [id] */
		if (line[0] == '[') {
			rb = strchr(line, ']');
			if (!rb || rb[1] != '\0' || rb == line + 1) {
				log_printf(LOG_WARNING, "%s:%u: malformed entry header '%s'; ignoring\r\n", displayPath, lineNum, line);
				continue;
			}

			finalizeCurEntry(ctx);
			ctx->cur = malloc(sizeof(*ctx->cur));
			memset(ctx->cur, 0, sizeof(*ctx->cur));

			*rb = '\0';
			ctx->cur->id = strdup(line + 1);
			continue;
		}

		indented = (line[0] == '\t');
		if (indented) {
			line++;
			llen--;
		}

		eq = strchr(line, '=');
		if (!eq || eq == line) {
			log_printf(LOG_WARNING, "%s:%u: line has no key=value form; ignoring\r\n", displayPath, lineNum);
			continue;
		}

		*eq = '\0';
		if (indented)
			handleEntryKey(ctx, line, eq + 1);
		else
			handleGlobalKey(ctx, line, eq + 1);
	}
	ctx->srcPart = savedPart;
	ctx->srcFs = savedFs;
}

static int npllEnsureFS(const struct npllOrigin *origin, char *pathspec, const char **pathOut) {
	struct partition *part;
	struct filesystem *fs;
	int ret;

	ret = resolvePath(pathspec, origin->part, origin->fs, &part, &fs, pathOut);
	if (ret != 0) {
		log_printf(LOG_ERROR, "npllEsnureFS: resolvePath returned %d\r\n", ret);
		return ret;
	}

	if (FS_MountedPartition != part || FS_Mounted != fs) {
		ret = FS_Mount(fs, part);
		if (ret != 0) {
			log_printf(LOG_ERROR, "FS_Mount failed: %d\r\n", ret);
			return ret;
		}
	}

	return 0;
}

/*
 * Pre-entry actions for Wii modifiers and generic executable VI handoff.
 */
static u32 preEntryIOSVer;
static bool preEntryMINISD;
/* a MINI to replace ours with, the 'boot' build for 'minisd', else the 'linux' build; NULL to leave ours be */
static void *preEntryMINI;
static bool preEntryLibogcMem;

static void preEntryHook(void) {
	enum MINI_Err err;

	if (preEntryIOSVer)
		H_WiiReloadIOS(preEntryIOSVer);
	if (preEntryMINI) {
		if (!H_WiiJumpMINI(preEntryMINI)) {
			log_puts(LOG_ERROR, "Replacement MINI never signalled ready");
			preEntryMINISD = false;
		}
		/* we need to ask it for things, so sync back up with it */
		else {
			err = MINI_Init();
			if (err != MINI_OK) {
				log_printf(LOG_ERROR, "MINI_Init after reload failed: %d\r\n", err);
				preEntryMINISD = false;
			}
			/* the new one has none of the MEM1 maps; the 'boot' build has no use for them */
			else if (!preEntryMINISD)
				H_MemTrainSendMaps();
		}
	}
	if (preEntryMINISD) {
		err = MINI_IPCPost(IPC_MINI_CODE_SDHC_DISCOVER, 0, 0);
		if (err != MINI_OK)
			log_printf(LOG_ERROR, "MINI SDHC Discover failed: %d\r\n", err); /* can't really recover */
	}
	/* Force libogc to reset memory state, IOS doesn't do it for us when not launching a PPC title */
	if (preEntryLibogcMem) {
		*(vu32 *)(MEM1_CACHED_BASE + 0x3100) = 0;
		*(vu32 *)(MEM1_CACHED_BASE + 0x3104) = 0;
		*(vu32 *)(MEM1_CACHED_BASE + 0x3108) = 0;
		*(vu32 *)(MEM1_CACHED_BASE + 0x310c) = 0;
		*(vu32 *)(MEM1_CACHED_BASE + 0x3110) = 0;
		dcache_flush((void *)(MEM1_CACHED_BASE + 0x3100), 0x14);
	}
}

static void installPreEntryHook(struct npllEntry *ne) {
	preEntryIOSVer = 0;
	preEntryMINISD = false;
	preEntryMINI = NULL;
	H_PreEntryMEM1 = H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII &&
	                 (ne->type == NPLL_TYPE_GENERIC || ne->type == NPLL_TYPE_GENERIC_DOL) &&
	                 (ne->mods & NPLL_MOD_IOS) && ne->ios;
	preEntryLibogcMem = (ne->type == NPLL_TYPE_GENERIC || ne->type == NPLL_TYPE_GENERIC_DOL) &&
	                    (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE || H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII);
	H_PreEntryHook = preEntryLibogcMem ? preEntryHook : NULL;

	if (H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII)
		return;

	if (ne->mods & NPLL_MOD_IOS)
		preEntryIOSVer = ne->ios;
	if (ne->mods & NPLL_MOD_MINI_SD)
		preEntryMINISD = true;

	/* reloading IOS replaces MINI anyways, otherwise MINI stays loaded, so give it the build that suits */
	if (!(ne->mods & NPLL_MOD_IOS) && MINI_ValidInfoHdr() == MINI_OK)
		preEntryMINI = H_WiiStageMINI(preEntryMINISD ? MINI_VARIANT_BOOT : MINI_VARIANT_LINUX);

	if (preEntryIOSVer || preEntryMINISD || preEntryMINI)
		H_PreEntryHook = preEntryHook;
}

/*
 * Reloading IOS needs the IOS kernel image in RAM, so read it from NAND now,
 * before anything below opens files and before the drivers are torn down
 */
static int npllPreloadIOS(const struct npllEntry *ne) {
	int ret;

	if (!(ne->mods & NPLL_MOD_IOS) || !ne->ios)
		return 0;

	ret = H_WiiPreloadIOS(ne->ios);
	if (ret)
		log_printf(LOG_ERROR, "Failed to preload IOS%u for reload: %d\r\n", ne->ios, ret);
	return ret;
}

static void npllBootLinux(struct npllEntry *ne) {
	int fd, ret;
	const char *path;
	struct linuxBootFiles files;
	struct memRange reserved[64];
	void *temporaryDTB = NULL;
	size_t reservedCount = 0;
	u32 dtbExtra, cmdlineFlags = 0;
	bool dtbSupport = false;
	enum pool_idx initrdPool = POOL_ANY;

	memset(&files, 0, sizeof(files));
	if (npllPreloadIOS(ne))
		return;
	IOStats_MarkStart();

	if (ne->dtbPath) {
		if (L_LoadDTBSupport()) {
			log_puts(LOG_ERROR, "npllBootLinux: failed to load device tree support");
			goto fail;
		}
		dtbSupport = true;

		if (npllEnsureFS(&ne->dtbOrigin, ne->dtbPath, &path))
			goto fail;

		fd = FS_Open(path);
		dtbExtra = 2048u + (ne->cmdline ? (u32)strlen(ne->cmdline) + 1u : 0u);

		if (fd < 0 || L_LoadAuxFile(fd, POOL_ANY, &temporaryDTB, 0, &files.dtbSize)) {
			log_printf(LOG_ERROR, "npllBootLinux: failed to load device tree: %d\r\n", fd);
			goto fail;
		}

		ret = L_CollectReserved(temporaryDTB, reserved, 64, &reservedCount);
		if (ret) {
			log_printf(LOG_ERROR, "npllBootLinux: failed to collect DT reservations: %d\r\n", ret);
			goto fail;
		}

		ret = L_RelocateNetConfigDat(reserved, reservedCount);
		if (ret) {
			log_printf(LOG_ERROR, "npllBootLinux: failed to relocate network config: %d\r\n", ret);
			goto fail;
		}

		files.dtb = M_PoolAllocAvoid(POOL_MEM1, files.dtbSize + dtbExtra, 64, reserved, reservedCount);
		if (!files.dtb) {
			log_puts(LOG_ERROR, "npllBootLinux: no non-reserved space available for DTB");
			goto fail;
		}

		memcpy(files.dtb, temporaryDTB, files.dtbSize);
		free(temporaryDTB);
		temporaryDTB = NULL;
	}

	if (ne->initrdPath) {
		/*
		 * The linux-wiiu bootwrapper only maps the first 256 MiB of
		 * MEM2.  The initrd must be accessible to it.
		 */
		if (!files.dtb && H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U &&
		    (ne->mods & NPLL_MOD_LINUX_LDR_CMDLINE)) {
			reserved[reservedCount++] = (struct memRange) {
				.start = MEM2_PHYS_BASE + 0x10000000u,
				.size = MEM2_SIZE_WIIU - 0x10000000u,
			};
			initrdPool = POOL_MEM2;
		}

		if (npllEnsureFS(&ne->initrdOrigin, ne->initrdPath, &path))
			goto fail;

		fd = FS_Open(path);
		if (fd < 0 || L_LoadAuxFileAvoid(fd, initrdPool, &files.initrd, 0, &files.initrdSize, reserved, reservedCount)) {
			log_printf(LOG_ERROR, "npllBootLinux: failed to load initrd: %d\r\n", fd);
			goto fail;
		}
	}

	if (files.dtb) {
		if (L_PrepareDTB(&files, ne->cmdline))
			goto fail;
	}

	if (npllEnsureFS(&ne->execOrigin, ne->execPath, &path))
		goto fail;

	fd = FS_Open(path);
	if (fd < 0) {
		log_printf(LOG_ERROR, "npllBootLinux: FS_Open returned %d\r\n", fd);
		goto fail;
	}

	if (ne->mods & NPLL_MOD_DKP_CMDLINE)
		cmdlineFlags |= ELF_LINUX_CMDLINE_DKP;
	if (ne->mods & NPLL_MOD_LINUX_LDR_CMDLINE)
		cmdlineFlags |= ELF_LINUX_CMDLINE_LNXLDR;

	installPreEntryHook(ne);
	ret = ELF_LoadLinuxFile(fd, files.dtb, files.initrd, files.initrdSize, ne->cmdline, cmdlineFlags);
	log_printf(LOG_ERROR, "npllBootLinux: ELF_LoadLinuxFile returned %d\r\n", ret);

fail:
	free(temporaryDTB);
	free(files.dtb);
	free(files.initrd);
	if (dtbSupport)
		L_UnloadDTBSupport();
}

static void npllBootELF(struct npllEntry *ne) {
	int fd, ret;
	const char *path;

	if (npllPreloadIOS(ne))
		return;
	if (npllEnsureFS(&ne->execOrigin, ne->execPath, &path))
		return;

	fd = FS_Open(path);
	if (fd < 0) {
		log_printf(LOG_ERROR, "npllBootELF: FS_Open returned %d\r\n", fd);
		return;
	}

	installPreEntryHook(ne);
	ret = ELF_LoadFile(fd);
	log_printf(LOG_ERROR, "npllBootELF: ELF_LoadFile returned %d\r\n", ret);
}

static void npllBootDOL(struct npllEntry *ne) {
	int fd, ret;
	const char *path;

	if (npllPreloadIOS(ne))
		return;
	if (npllEnsureFS(&ne->execOrigin, ne->execPath, &path))
		return;

	fd = FS_Open(path);
	if (fd < 0) {
		log_printf(LOG_ERROR, "npllBootDOL: FS_Open returned %d\r\n", fd);
		return;
	}

	installPreEntryHook(ne);
	ret = DOL_LoadFile(fd);
	log_printf(LOG_ERROR, "npllBootDOL: DOL_LoadFile returned %d\r\n", ret);
}

static void npllBootChannel(struct npllEntry *ne) {
	u32 ios = 0;
	int ret;

	if (H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII) {
		log_puts(LOG_ERROR, "npllBootChannel: channel boot is Wii-only");
		return;
	}

	log_printf(LOG_INFO, "Booting channel %08x-%08x\r\n", ne->titleidHi, ne->titleidLo);

	/* the TMD names the IOS to use, also fails cleanly for titles that aren't installed */
	ret = H_WiiPreloadChannel(ne->titleidHi, ne->titleidLo, &ios);
	if (ret) {
		log_printf(LOG_ERROR, "Failed to prepare channel %08x-%08x: %d\r\n", ne->titleidHi, ne->titleidLo, ret);
		return;
	}

	H_WiiBootChannel(ne->titleidHi, ne->titleidLo, ios);
	/* does not return */
}

static void npllBoot(struct npllEntry *ne) {
	switch (ne->type) {
	case NPLL_TYPE_LINUX: {
		npllBootLinux(ne);
		break;
	}
	case NPLL_TYPE_GENERIC: {
		npllBootELF(ne);
		break;
	}
	case NPLL_TYPE_GENERIC_DOL: {
		npllBootDOL(ne);
		break;
	}
	case NPLL_TYPE_CHANNEL: {
		npllBootChannel(ne);
		break;
	}
	default:
		break;
	}
}

#ifdef EMBEDDED

/* USB storage can show up well after the drivers are done initializing */
#define MEDIUM_TIMEOUT_US (10 * 1000 * 1000)

extern char C_EmbeddedConfig[];

/* does this partition hold the file we were launched from? */
static bool hasFile(struct partition *part, const char *path) {
	struct filesystem *fs;
	int fd;

	fs = FS_Probe(part);
	if (!fs)
		return false;

	if ((FS_MountedPartition != part || FS_Mounted != fs) && FS_Mount(fs, part))
		return false;

	fd = FS_Open(path);
	if (fd < 0)
		return false;

	FS_Close(fd);
	return true;
}

/* look on every device whose name starts with `hint` (all of them if NULL) */
static bool searchSelf(struct npllOrigin *origin, const char *hint, const char *path) {
	struct blockDevice *bdev;
	uint i, j;

	FS_Lock();
	for (i = 0; i < B_NumDevices; i++) {
		bdev = B_Devices[i];
		if (hint && memcmp(bdev->name, hint, strlen(hint)))
			continue;

		for (j = 0; j < bdev->numPartitions; j++) {
			if (!hasFile(bdev->partitions[j], path))
				continue;

			origin->part = FS_MountedPartition;
			origin->fs = FS_Mounted;
			FS_Unlock();
			return true;
		}
	}
	FS_Unlock();
	return false;
}

/* work out what `self:` means from the libogc-style path we were launched from */
static void findSelf(struct npllOrigin *origin) {
	static const struct {
		const char *prefix;
		const char *bdev;
	} devices[] = {
		{ "sd",    "sdhci0" },
		{ "usb",   "usb" },
		{ "carda", "sdgecko-a" },
		{ "cardb", "sdgecko-b" },
		{ "sd2",   "sdgecko-sp2" },
		{ "dvd",   "di" },
	};
	const char *path, *hint = NULL;
	size_t len;
	u64 start = mftb();
	uint i;

	path = strchr(C_LaunchPath, ':');
	if (!path)
		return;

	len = (size_t)(path - C_LaunchPath);
	for (i = 0; i < sizeof(devices) / sizeof(devices[0]); i++) {
		if (strlen(devices[i].prefix) == len && !memcmp(C_LaunchPath, devices[i].prefix, len))
			hint = devices[i].bdev;
	}
	/* the SD slot is a Wii (U) thing, a GameCube's SD card is in some adapter */
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE && hint && !strcmp(hint, "sdhci0"))
		hint = "sdgecko";

	path++;
	while (*path == '/')
		path++;

	do {
		B_WaitForScans();
		if (searchSelf(origin, hint, path))
			return;
		TH_Sleep(100 * 1000);
	} while (!T_HasElapsed(start, MEDIUM_TIMEOUT_US));

	/* the prefix may not have meant what we thought */
	if (hint && searchSelf(origin, NULL, path))
		return;

	log_printf(LOG_ERROR, "couldn't find '%s' for self:\r\n", C_LaunchPath);
}

static void waitForMedium(const char *spec) {
	const char *name, *end;
	size_t len;
	u64 start = mftb();

	if (!spec || !memcmp(spec, "self", 4))
		return;

	end = strchr(spec, ',');
	if (!end || end > strchr(spec, ':'))
		end = strchr(spec, ':');
	len = (size_t)(end - spec);

	name = resolveMediumAlias(spec, len);
	if (name)
		len = strlen(name);
	else
		name = spec;

	while (!findBdevByName(name, len) && !T_HasElapsed(start, MEDIUM_TIMEOUT_US))
		TH_Sleep(100 * 1000);
	B_WaitForScans();
}

void C_BootEmbedded(void) {
	struct npllCtx ctx;
	struct npllEntry *ne = NULL;
	struct npllOrigin self = { 0 };
	uint i;
	int ret;

	/* only go looking if it's used, before parsing chops the config up */
	if (strstr(C_EmbeddedConfig, "self:"))
		findSelf(&self);

	memset(&ctx, 0, sizeof(ctx));
	FS_Lock();
	parseFile(&ctx, C_EmbeddedConfig, self.part, self.fs, "embedded config");
	finalizeCurEntry(&ctx);
	FS_Unlock();

	for (i = 0; !ctx.aborted && ctx.defaultId && i < ctx.numEntries; i++) {
		if (!strcmp(ctx.entries[i]->id, ctx.defaultId))
			ne = ctx.entries[i];
	}
	if (!ne) {
		log_puts(LOG_ERROR, "no usable default entry in the embedded config");
		return;
	}

	if (ctx.hasVIMode) {
		ret = H_VISetModeTier(VI_MODE_CHOICE_CONF, ctx.viMode);
		if (ret)
			log_printf(LOG_ERROR, "Config video mode selection failed: %d\r\n", ret);
	}

	waitForMedium(ne->execPath);
	waitForMedium(ne->initrdPath);
	waitForMedium(ne->dtbPath);

	/* as for a menu action */
	TH_Quiesce();
	npllBoot(ne);
}

#else /* !EMBEDDED */

static void npllSelectedCB(struct menuEntry *entry) {
	struct npllEntry *ne = (struct npllEntry *)entry->data[DATA_IDX_NPLL];

	assert(ne);
	npllBoot(ne);
}

/*
 * Probe the current partition for npll.cfg, parse it, and emit menu entries.
 * On success returns the number of entries (may be 0). On hard parse failure
 * returns -1. Absent file returns 0 without complaint.
 */
static int npllProbe(struct menuEntry **entriesOut, int *timeoutOut, uint *defaultOut, u32 *globalsOut) {
	static const char *paths[3] = { "npll.cfg", "boot/npll.cfg", NULL };
	struct npllCtx ctx;
	struct menuEntry *menuEntries = NULL;
	char *buf = NULL;
	const char *path;
	int fd, ret;
	ssize_t got, size = 0;
	uint menuCap = 0, i;
	bool success = false;

	i = 0;
	while ((path = paths[i++])) {
		fd = FS_Open(path);
		if (fd == -ENOENT)
			continue;
		else if (fd < 0) {
			log_printf(LOG_ERROR, "FS_Open on %s failed: %d\r\n", path, fd);
			continue;
		}

		size = FS_GetSize(fd);
		if (size <= 0) {
			log_printf(LOG_ERROR, "FS_GetSize on %s failed: %zd\r\n", path, size);
			FS_Close(fd);
			continue;
		}

		buf = malloc((size_t)size + 1);
		got = FS_Read(fd, buf, (size_t)size);
		FS_Close(fd);

		if (got != size) {
			log_printf(LOG_ERROR, "FS_Read on %s failed: %d\r\n", path, (int)got);
			free(buf);
			continue;
		}

		success = true;
		break;
	}
	if (!success)
		return 0;
	buf[size] = '\0';

	memset(&ctx, 0, sizeof(ctx));
	ctx.timeout = -1;
	ctx.srcPart = FS_MountedPartition;
	ctx.srcFs = FS_Mounted;

	parseFile(&ctx, buf, ctx.srcPart, ctx.srcFs, path);
	finalizeCurEntry(&ctx);
	free(buf);

	if (ctx.aborted) {
		for (i = 0; i < ctx.numEntries; i++)
			freeNPLLEntry(ctx.entries[i]);
		free(ctx.entries);
		free(ctx.defaultId);
		return -1;
	}

	if (!(globalsSet & CONFIG_GLOBAL_VI_MODE) && ctx.hasVIMode && (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE || H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII)) {
		*globalsOut |= CONFIG_GLOBAL_VI_MODE;
		ret = H_VISetModeTier(VI_MODE_CHOICE_CONF, ctx.viMode);
		if (ret)
			log_printf(LOG_ERROR, "Config video mode selection failed: %d\r\n", ret);
	}

	if (!(globalsSet & CONFIG_GLOBAL_TIMEOUT) && ctx.hasTimeout) {
		*timeoutOut = ctx.timeout;
		*globalsOut |= CONFIG_GLOBAL_TIMEOUT;
	}

	if (!(globalsSet & CONFIG_GLOBAL_DEFAULT) && ctx.defaultId) {
		free(pendingDefaultId);
		pendingDefaultId = ctx.defaultId;
		ctx.defaultId = NULL;
		*globalsOut |= CONFIG_GLOBAL_DEFAULT;
	}
	free(ctx.defaultId);

	if (pendingDefaultId) {
		for (i = 0; i < ctx.numEntries; i++) {
			if (!strcmp(ctx.entries[i]->id, pendingDefaultId)) {
				*defaultOut = i;
				*globalsOut |= CONFIG_GLOBAL_DEFAULT;
				free(pendingDefaultId);
				pendingDefaultId = NULL;
				break;
			}
		}
	}

	if (ctx.numEntries == 0) {
		free(ctx.entries);
		*entriesOut = NULL;
		return 0;
	}

	/* materialize menu entries pointing at the per-entry npll structs */
	ensureEntryCapacity(&menuEntries, &menuCap, 0, ctx.numEntries);
	for (i = 0; i < ctx.numEntries; i++) {
		struct npllEntry *ne = ctx.entries[i];
		size_t nl;

		memset(&menuEntries[i], 0, sizeof(menuEntries[i]));

		nl = strlen(ne->name);
		if (nl >= sizeof(menuEntries[i].name))
			nl = sizeof(menuEntries[i].name) - 1;
		memcpy(menuEntries[i].name, ne->name, nl);
		menuEntries[i].name[nl] = '\0';

		menuEntries[i].selected = npllSelectedCB;
		menuEntries[i].data[DATA_IDX_NPLL] = (u32)(uintptr_t)ne;
		menuEntries[i].data[DATA_IDX_KIND] = KIND_NPLL;
	}
	free(ctx.entries);

	*entriesOut = menuEntries;
	return (int)ctx.numEntries;
}

/*
 * Orchestrator: try both parsers, merge results.
 */
int C_Probe(struct menuEntry **entriesOut, int *timeoutOut, uint *defaultOut, uint *globalsOut) {
	struct menuEntry *npllEnts = NULL, *gbEnts = NULL, *merged;
	int npllN, gbN, npllTimeout = -1, gbTimeout = -1;
	uint i, npllDefault = 0, gbDefault = 0;
	u32 npllGlobals = 0, gbGlobals = 0;

	*timeoutOut = -1;
	*defaultOut = 0;
	*entriesOut = NULL;
	*globalsOut = 0;

	npllN = npllProbe(&npllEnts, &npllTimeout, &npllDefault, &npllGlobals);
	if (npllN < 0)
		return -1;

	gbN = gumbootProbe(&gbEnts, &gbTimeout, &gbDefault, &gbGlobals);
	if (gbN < 0) {
		for (i = 0; i < (uint)npllN; i++)
			C_FreeEntryData(&npllEnts[i]);
		free(npllEnts);
		return -1;
	}

	/* npll.cfg is discovered before gumboot.lst on the same partition. */
	if (npllGlobals & CONFIG_GLOBAL_TIMEOUT) {
		*timeoutOut = npllTimeout;
		*globalsOut |= CONFIG_GLOBAL_TIMEOUT;
	}
	else if (!(globalsSet & CONFIG_GLOBAL_TIMEOUT) && (gbGlobals & CONFIG_GLOBAL_TIMEOUT)) {
		*timeoutOut = gbTimeout;
		*globalsOut |= CONFIG_GLOBAL_TIMEOUT;
	}

	if (npllGlobals & CONFIG_GLOBAL_DEFAULT) {
		*defaultOut = npllDefault;
		*globalsOut |= CONFIG_GLOBAL_DEFAULT;
	}
	else if (!(globalsSet & CONFIG_GLOBAL_DEFAULT) && (gbGlobals & CONFIG_GLOBAL_DEFAULT)) {
		*defaultOut = (uint)npllN + gbDefault;
		*globalsOut |= CONFIG_GLOBAL_DEFAULT;
	}

	globalsSet |= npllGlobals | gbGlobals;
	if (pendingDefaultId) {
		*defaultOut = (uint)-1;
		*globalsOut |= CONFIG_DEFAULT_PENDING;
	}

	if (npllN + gbN == 0) {
		free(npllEnts);
		free(gbEnts);
		return 0;
	}

	merged = malloc(sizeof(*merged) * (uint)(npllN + gbN));
	if (npllN)
		memcpy(merged, npllEnts, sizeof(*merged) * (uint)npllN);
	if (gbN)
		memcpy(merged + npllN, gbEnts, sizeof(*merged) * (uint)gbN);

	free(npllEnts);
	free(gbEnts);

	*entriesOut = merged;
	return npllN + gbN;
}

#endif /* !EMBEDDED */
