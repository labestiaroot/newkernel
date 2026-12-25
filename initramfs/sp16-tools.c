/*
 * The start image's own programs in one: PID 1 and the command-line tools.
 *
 * Each program linked on its own carries its own copy of the C library, about
 * 460 KB, and the start image stays in memory for as long as the kernel runs.
 * build-initramfs.sh compiles every program with its main() renamed, links them
 * with this file, and gives the result a hard link for each name.
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int init_main(int argc, char **argv);
int fb_postcode_main(int argc, char **argv);
int ramoops_probe_main(int argc, char **argv);
int rt_tune_main(int argc, char **argv);
int dsf_probe_main(int argc, char **argv);
int wdog_main(int argc, char **argv);
int splash_main(int argc, char **argv);

static const struct {
	const char *name;
	int (*run)(int argc, char **argv);
} programs[] = {
	{ "init", init_main },
	{ "sp16-fb-postcode", fb_postcode_main },
	{ "sp16-ramoops-probe", ramoops_probe_main },
	{ "sp16-rt-tune", rt_tune_main },
	{ "sp16-dsf-probe", dsf_probe_main },
	{ "sp16-wdog", wdog_main },
	{ "sp16-splash", splash_main },
};

int main(int argc, char **argv)
{
	const char *name = argc > 0 ? argv[0] : "";
	const char *slash = strrchr(name, '/');
	size_t i;

	if (slash)
		name = slash + 1;
	for (i = 0; i < sizeof(programs) / sizeof(programs[0]); i++)
		if (!strcmp(name, programs[i].name))
			return programs[i].run(argc, argv);

	/* The kernel panics when PID 1 ends, so never refuse to be it. */
	if (getpid() == 1)
		return init_main(argc, argv);

	fprintf(stderr, "sp16-tools: no program is called \"%s\"\n", name);
	return 127;
}
