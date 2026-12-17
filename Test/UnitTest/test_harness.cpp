// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// The test harness runtime and the unit test entry point.
// ----------------------------------------------------------------------------

#include "test_harness.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

/** @brief Failures recorded against the test currently running. */
static int current_failures = 0;

/* See header for documentation. */
std::vector<test_case> &test_registry()
{
	static std::vector<test_case> registry;
	return registry;
}

/* See header for documentation. */
test_registrar::test_registrar(
	const char *suite,
	const char *name,
	void (*fn)())
{
	test_case entry;
	entry.suite = suite;
	entry.name = name;
	entry.fn = fn;
	test_registry().push_back(entry);
}

/* See header for documentation. */
std::string test_format(
	double value)
{
	char buffer[64];
	std::snprintf(buffer, sizeof(buffer), "%.9g", value);
	return std::string(buffer);
}

/* See header for documentation. */
void test_record_failure(
	const char *file,
	int line,
	const std::string &detail)
{
	const char *base = std::strrchr(file, '/');
	base = base ? (base + 1) : file;

	current_failures++;
	printf("        %s:%d: %s\n", base, line, detail.c_str());
}

/**
 * @brief Run every registered test, or those matching a filter.
 *
 * @param filter   A substring of "suite.name", or nullptr for all tests.
 *
 * @return The process return code.
 */
static int run_tests(
	const char *filter)
{
	std::vector<test_case> &registry = test_registry();

	std::stable_sort(registry.begin(), registry.end(),
					 [](const test_case &a, const test_case &b)
					 {
						 return std::strcmp(a.suite, b.suite) < 0;
					 });

	int ran = 0;
	int failed = 0;
	int skipped = 0;
	const char *suite = nullptr;

	for (const test_case &entry : registry)
	{
		std::string full = std::string(entry.suite) + "." + entry.name;
		if (filter && (full.find(filter) == std::string::npos))
		{
			skipped++;
			continue;
		}

		if (!suite || std::strcmp(suite, entry.suite))
		{
			suite = entry.suite;
			printf("\n%s\n", suite);
		}

		current_failures = 0;
		entry.fn();
		ran++;

		if (current_failures)
		{
			failed++;
			printf("    FAIL  %s (%d failed check(s))\n", entry.name, current_failures);
		}
		else
		{
			printf("    ok    %s\n", entry.name);
		}
	}

	printf("\n");
	if (skipped)
	{
		printf("%d test(s) skipped by filter '%s'\n", skipped, filter);
	}
	if (!ran)
	{
		if (filter)
		{
			printf("ERROR: no test matched filter '%s'\n\n", filter);
		}
		else
		{
			printf("ERROR: no tests are registered\n\n");
		}

		return 2;
	}

	if (failed)
	{
		printf("FAILED: %d of %d test(s)\n\n", failed, ran);
		return 1;
	}

	printf("PASSED: %d test(s)\n\n", ran);
	return 0;
}

/**
 * @brief The unit test entry point.
 *
 * @param argc   The argument count.
 * @param argv   The argument list.
 *
 * @return The process return code.
 */
int main(
	int argc,
	char **argv)
{
	const char *filter = nullptr;

	for (int i = 1; i < argc; i++)
	{
		if (!std::strcmp(argv[i], "--help"))
		{
			printf("Usage: oklab-test [--list] [--filter SUBSTRING]\n\n");
			printf("Unit tests for oklab_core. With no arguments every test runs.\n");
			printf("--filter keeps only the tests whose 'suite.name' contains\n");
			printf("SUBSTRING. Exits 0 if every test passed, 1 if any failed,\n");
			printf("and 2 on a bad argument or if no test ran at all.\n");
			return 0;
		}

		if (!std::strcmp(argv[i], "--list"))
		{
			for (const test_case &entry : test_registry())
			{
				printf("%s.%s\n", entry.suite, entry.name);
			}

			return 0;
		}

		if (!std::strcmp(argv[i], "--filter"))
		{
			if (i + 1 >= argc)
			{
				printf("ERROR: --filter expects a value\n");
				return 2;
			}

			filter = argv[++i];
			continue;
		}

		printf("ERROR: unknown option '%s'\n", argv[i]);
		return 2;
	}

	return run_tests(filter);
}
