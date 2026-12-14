/*
 * script.c - scripted button input. See script.h.
 */
#include "script.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hal.h"

static FILE *script;
static uint32_t held, until;

bool pk_script_open(const char *path)
{
	script = fopen(path, "r");
	if (!script) fprintf(stderr, "cannot open script %s\n", path);
	return script != NULL;
}

static uint32_t parse_buttons(const char *s)
{
	static const struct { const char *name; uint32_t bit; } names[] = {
		{"up", PB_UP}, {"down", PB_DOWN}, {"left", PB_LEFT},
		{"right", PB_RIGHT}, {"a", PB_A}, {"b", PB_B}, {"x", PB_X},
		{"y", PB_Y}, {"l", PB_L}, {"r", PB_R}, {"select", PB_SELECT},
		{"start", PB_START}, {"none", 0}
	};
	uint32_t bits = 0;
	char buf[128], *tok, *save;

	snprintf(buf, sizeof(buf), "%s", s);
	for (tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
		size_t i;
		for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
			if (!strcmp(tok, names[i].name)) bits |= names[i].bit;
	}
	return bits;
}

uint32_t pk_script_buttons(uint32_t now, bool *quit,
                           void (*shot)(const char *file))
{
	char line[256], a[128], b[128];

	while (script && (int32_t)(now - until) >= 0) {
		if (!fgets(line, sizeof(line), script)) {
			fclose(script);
			script = NULL;
			held = 0;
			break;
		}
		if (line[0] == '#' || line[0] == '\n') continue;
		a[0] = b[0] = 0;
		if (sscanf(line, "%127s %127s", a, b) < 1) continue;
		if (!strcmp(a, "quit")) {
			*quit = true;
			break;
		}
		if (!strcmp(a, "shot")) {
			if (shot) shot(b[0] ? b : "pocket-shot.bmp");
			continue;
		}
		held = parse_buttons(a);
		until = now + (uint32_t)atoi(b);
	}
	return held;
}
