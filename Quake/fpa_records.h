/* Private reader for Angband's name-delimited monster and quest records. */
#ifndef FPA_RECORDS_H
#define FPA_RECORDS_H
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static char *next_line(char **text)
{
	char *line = *text;
	char *end = line + strcspn(line, "\r\n");
	if (*end) {
		char eol = *end;
		*end++ = 0;
		if (eol == '\r' && *end == '\n')
			++end;
	}
	*text = end;
	while (isspace((unsigned char)*line))
		++line;
	return line;
}

static int read_number(const char *text, int *value)
{
	char *end;
	long n;
	errno = 0;
	n = strtol(text, &end, 0);
	if (errno || end == text || *end || n < INT_MIN || n > INT_MAX)
		return 0;
	*value = (int)n;
	return 1;
}

/* One allocation for each name. The host frees the file after parsing. */
static char *copy_name(const char *name)
{
	size_t bytes = strlen(name) + 1;
	char *copy = malloc(bytes);
	if (copy)
		memcpy(copy, name, bytes);
	return copy;
}
#endif
