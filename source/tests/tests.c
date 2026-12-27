// Test registry.
#include <stdio.h>
#include <string.h>
#include "kat.h"
#include "tests_table.h"

#define TABLE_COUNT ((int)(sizeof(kat_tests) / sizeof(kat_tests[0])))

int kat_test_count;

const char* const kat_class_names[KAT_CLASSES] = { "none", "spec", "quirk", "illdef" };

void kat_add(const char* id, kat_fn fn, int param)
{
	const char* next = kat_test_count < TABLE_COUNT ? kat_tests[kat_test_count].id : "the end";
	if (strcmp(next, id) != 0)
	{
		char msg[2 * KAT_ID_LEN + 64];
		snprintf(msg, sizeof(msg), "%s registered where tests.tsv has %s", id, next);
		kat_fatal(msg);
	}
	kat_tests[kat_test_count].fn = fn;
	kat_tests[kat_test_count++].param = param;
}

void kat_register_all(void)
{
	kat_register_raster();
	kat_register_special_positions();
	kat_register_vinput();
	kat_register_vs();
	kat_register_vs_output();
	kat_register_vs_unwritten();
	kat_register_vs_stale();
	kat_register_gs();
	kat_register_gs_stale();
	kat_register_tex();
	kat_register_tev();
	kat_register_light();
	kat_register_proctex();
	kat_register_fog();
	kat_register_fragop();
	kat_register_fb();
	kat_register_cmdbuf();
	kat_register_canary();
	if (kat_test_count == TABLE_COUNT)
		return;
	char msg[KAT_ID_LEN + 64];
	snprintf(msg, sizeof(msg), "%s is in tests.tsv but nothing registers it", kat_tests[kat_test_count].id);
	kat_fatal(msg);
}
