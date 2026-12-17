// Copyright 2026 Akash Verma
// SPDX-License-Identifier: Apache-2.0
// ----------------------------------------------------------------------------
// A minimal test harness for the oklab_core unit tests.
//
// astcenc uses gtest for this tier. This does not, for one reason: oklab_core
// links against nothing, and that is the invariant the whole build exists to
// protect. A test binary that pulls a framework in over the network at
// configure time would make the one target that must stay dependency free the
// only one that cannot be built offline. The checks below are the handful of
// gtest macros this project actually uses, and nothing else.
//
// Assertions record and continue rather than abort, so one run reports every
// broken expectation in a test rather than only the first.
//
// Swapping this for gtest later is mechanical: TEST() already has gtest's
// shape, and CHECK_* map onto EXPECT_* one for one.
// ----------------------------------------------------------------------------

#ifndef TEST_HARNESS_H_INCLUDED
#define TEST_HARNESS_H_INCLUDED

#include <string>
#include <vector>

/**
 * @brief One registered test, as recorded by the TEST() macro.
 */
struct test_case
{
	/** @brief The suite name, used to group the output. */
	const char* suite;

	/** @brief The test name within the suite. */
	const char* name;

	/** @brief The test body. */
	void (*fn)();
};

/**
 * @brief The registry of every test linked into the binary.
 *
 * A function local static, so that registration from a static initializer in
 * any translation unit cannot race the registry's own construction.
 *
 * @return The mutable registry.
 */
std::vector<test_case>& test_registry();

/**
 * @brief Record one failed assertion against the running test.
 *
 * @param file     The source file of the assertion.
 * @param line     The source line of the assertion.
 * @param detail   The rendered condition and values.
 */
void test_record_failure(
	const char* file,
	int line,
	const std::string& detail);

/**
 * @brief Render a floating point value for a failure message.
 *
 * @param value   The value to render.
 *
 * @return The value with enough digits to see a small difference.
 */
std::string test_format(
	double value);

/**
 * @brief Registers one test at static initialization time.
 */
struct test_registrar
{
	/**
	 * @brief Add a test to the registry.
	 *
	 * @param suite   The suite name.
	 * @param name    The test name.
	 * @param fn      The test body.
	 */
	test_registrar(
		const char* suite,
		const char* name,
		void (*fn)());
};

/**
 * @brief Define and register a test.
 *
 * Mirrors gtest's TEST(suite, name) { ... } spelling.
 */
#define TEST(suite, name)                                                    \
	static void test_body_##suite##_##name();                                \
	static test_registrar test_reg_##suite##_##name(                         \
		#suite, #name, test_body_##suite##_##name);                          \
	static void test_body_##suite##_##name()

/** @brief Fail unless the condition holds. */
#define CHECK_TRUE(cond)                                                     \
	do                                                                       \
	{                                                                        \
		if (!(cond))                                                         \
		{                                                                    \
			test_record_failure(__FILE__, __LINE__,                          \
				std::string("expected true: ") + #cond);                     \
		}                                                                    \
	} while (false)

/** @brief Fail unless the condition does not hold. */
#define CHECK_FALSE(cond)                                                    \
	do                                                                       \
	{                                                                        \
		if (cond)                                                            \
		{                                                                    \
			test_record_failure(__FILE__, __LINE__,                          \
				std::string("expected false: ") + #cond);                    \
		}                                                                    \
	} while (false)

/** @brief Fail unless two integers are equal. */
#define CHECK_EQ_INT(actual, expected)                                       \
	do                                                                       \
	{                                                                        \
		long long check_a = static_cast<long long>(actual);                  \
		long long check_b = static_cast<long long>(expected);                \
		if (check_a != check_b)                                              \
		{                                                                    \
			test_record_failure(__FILE__, __LINE__,                          \
				std::string(#actual) + " is " + std::to_string(check_a) +    \
				", expected " + std::to_string(check_b));                    \
		}                                                                    \
	} while (false)

/** @brief Fail unless two strings are equal. */
#define CHECK_EQ_STR(actual, expected)                                       \
	do                                                                       \
	{                                                                        \
		std::string check_a(actual);                                         \
		std::string check_b(expected);                                       \
		if (check_a != check_b)                                              \
		{                                                                    \
			test_record_failure(__FILE__, __LINE__,                          \
				std::string(#actual) + " is \"" + check_a +                  \
				"\", expected \"" + check_b + "\"");                         \
		}                                                                    \
	} while (false)

/** @brief Fail unless two values agree to within an absolute tolerance. */
#define CHECK_NEAR(actual, expected, tol)                                    \
	do                                                                       \
	{                                                                        \
		double check_a = static_cast<double>(actual);                        \
		double check_b = static_cast<double>(expected);                      \
		double check_d = check_a - check_b;                                  \
		check_d = (check_d < 0.0) ? -check_d : check_d;                      \
		if (!(check_d <= static_cast<double>(tol)))                          \
		{                                                                    \
			test_record_failure(__FILE__, __LINE__,                          \
				std::string(#actual) + " is " + test_format(check_a) +       \
				", expected " + test_format(check_b) +                       \
				" within " + test_format(static_cast<double>(tol)) +         \
				" (off by " + test_format(check_d) + ")");                   \
		}                                                                    \
	} while (false)

/** @brief Fail unless the first value is less than or equal to the second. */
#define CHECK_LE(smaller, larger)                                            \
	do                                                                       \
	{                                                                        \
		double check_a = static_cast<double>(smaller);                       \
		double check_b = static_cast<double>(larger);                        \
		if (!(check_a <= check_b))                                           \
		{                                                                    \
			test_record_failure(__FILE__, __LINE__,                          \
				std::string(#smaller) + " (" + test_format(check_a) +        \
				") is not <= " + #larger + " (" + test_format(check_b) +     \
				")");                                                        \
		}                                                                    \
	} while (false)

/** @brief Fail unless the first value is strictly less than the second. */
#define CHECK_LT(smaller, larger)                                            \
	do                                                                       \
	{                                                                        \
		double check_a = static_cast<double>(smaller);                       \
		double check_b = static_cast<double>(larger);                        \
		if (!(check_a < check_b))                                            \
		{                                                                    \
			test_record_failure(__FILE__, __LINE__,                          \
				std::string(#smaller) + " (" + test_format(check_a) +        \
				") is not < " + #larger + " (" + test_format(check_b) +      \
				")");                                                        \
		}                                                                    \
	} while (false)

/** @brief Fail unless the value is finite. */
#define CHECK_FINITE(value)                                                  \
	do                                                                       \
	{                                                                        \
		double check_v = static_cast<double>(value);                         \
		if (!(check_v == check_v) || (check_v > 1e300) ||                    \
		    (check_v < -1e300))                                              \
		{                                                                    \
			test_record_failure(__FILE__, __LINE__,                          \
				std::string(#value) + " is not finite: " +                   \
				test_format(check_v));                                       \
		}                                                                    \
	} while (false)

#endif
