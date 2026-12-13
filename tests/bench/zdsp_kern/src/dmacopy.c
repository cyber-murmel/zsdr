/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The copy of lib/dsp/dmacopy: the public names (a GDMA channel where the chip has one and the app enabled it,
 * else the model, memcpy) against the model on random sizes 1 .. 64 KiB, unaligned where the backend allows, and
 * the guard bytes around the destination; and the throughput of memcpy and of the channel, the size where the
 * channel pays off, and the cycles the CPU has free while a copy runs.
 */

#include <errno.h>

#include <zephyr/ztest.h>

#include <zdsp/dmacopy.h>
#include <zsdr/util/cycles.h>

#define BUFFER_BYTES 65536U
#define GUARD_BYTES 64U
#define RANDOM_COPIES 40
#define TIMED_BYTES 262144U
#define SENTINEL 0xA5U
#define POLL_LIMIT_CYCLES 200000000U

static uint8_t source[GUARD_BYTES + BUFFER_BYTES + GUARD_BYTES] __aligned(64);
static uint8_t target[GUARD_BYTES + BUFFER_BYTES + GUARD_BYTES] __aligned(64);
static uint32_t dmacopy_rng = 0x5EEDC0DEU;

static uint32_t random_word(void)
{
	dmacopy_rng ^= dmacopy_rng << 13;
	dmacopy_rng ^= dmacopy_rng >> 17;
	dmacopy_rng ^= dmacopy_rng << 5;
	return dmacopy_rng;
}

static void fill_source(void)
{
	for (size_t k = 0; k < sizeof(source); k++) {
		source[k] = (uint8_t)random_word();
	}
}

/* One copy with the source at @p source_offset and the destination at @p target_offset into the buffers. */
static void check_copy(size_t bytes, size_t source_offset, size_t target_offset, bool by_run)
{
	const uint8_t *from = source + GUARD_BYTES + source_offset;
	uint8_t *to = target + GUARD_BYTES + target_offset;
	struct zdsp_dmacopy copy;
	int error;

	memset(target, SENTINEL, sizeof(target));
	if (by_run) {
		error = zdsp_dmacopy_run(to, from, bytes);
	} else {
		error = zdsp_dmacopy_start(&copy, to, from, bytes);
		if (error == 0) {
			error = zdsp_dmacopy_wait(&copy, K_SECONDS(2));
			if (error != 0) {
				/* The channel must not write into the buffers (or the stack) after the test failed. */
				zdsp_dmacopy_abort(&copy);
			}
		}
	}
	zassert_equal(error, 0, "copy of %u bytes, offsets %u %u: %d", (unsigned int)bytes,
		      (unsigned int)source_offset, (unsigned int)target_offset, error);
	zassert_mem_equal(to, from, bytes, "copy of %u bytes, offsets %u %u", (unsigned int)bytes,
			  (unsigned int)source_offset, (unsigned int)target_offset);
	for (size_t k = 0; k < GUARD_BYTES + target_offset; k++) {
		zassert_equal(target[k], SENTINEL, "byte %u before the copy of %u bytes changed", (unsigned int)k,
			      (unsigned int)bytes);
	}
	for (size_t k = GUARD_BYTES + target_offset + bytes; k < sizeof(target); k++) {
		zassert_equal(target[k], SENTINEL, "byte %u after the copy of %u bytes changed", (unsigned int)k,
			      (unsigned int)bytes);
	}
}

/* The largest size the buffer takes at the offsets (never more than a size of the test). */
static size_t clip(size_t bytes, size_t source_offset, size_t target_offset)
{
	return MIN(bytes, BUFFER_BYTES - MAX(source_offset, target_offset));
}

ZTEST(zdsp_kern, test_dmacopy_fixed_sizes)
{
	static const size_t sizes[] = {1, 2, 3, 4, 5, 31, 32, 33, 63, 64, 65, 255, 256, 4091, 4092, 4093, 4096,
				       8184, 8192, 65471, 65472, 65473, 65535, 65536};

	fill_source();
	for (size_t k = 0; k < ARRAY_SIZE(sizes); k++) {
		const size_t bytes = ROUND_UP(sizes[k], ZDSP_DMACOPY_ALIGN);

		/* run takes any size (the tail past the alignment by memcpy), start the multiples. */
		check_copy(MIN(sizes[k], BUFFER_BYTES), 0, 0, true);
		check_copy(MIN(bytes, BUFFER_BYTES), 0, 0, bytes > zdsp_dmacopy_max_bytes());
	}
}

ZTEST(zdsp_kern, test_dmacopy_random_sizes_and_offsets)
{
	fill_source();
	for (uint32_t k = 0; k < RANDOM_COPIES; k++) {
		const size_t source_offset = (random_word() % 4U) * ZDSP_DMACOPY_ALIGN;
		const size_t target_offset = (random_word() % 4U) * ZDSP_DMACOPY_ALIGN;
		/* Sizes 1 .. 64 KiB, the small ones as often as the large. */
		const size_t raw = 1U + (random_word() >> (random_word() % 16U)) % BUFFER_BYTES;
		const size_t bytes = clip(raw, source_offset, target_offset);
		const size_t whole = clip(ROUND_UP(raw, ZDSP_DMACOPY_ALIGN), source_offset, target_offset);

		check_copy(bytes, source_offset, target_offset, true);
		check_copy(whole, source_offset, target_offset, whole > zdsp_dmacopy_max_bytes());
	}
}

ZTEST(zdsp_kern, test_dmacopy_start_refuses_what_it_cannot_do)
{
	struct zdsp_dmacopy copy;

	if (zdsp_dmacopy_max_bytes() != SIZE_MAX) {
		zassert_equal(zdsp_dmacopy_start(&copy, target, source, zdsp_dmacopy_max_bytes() + ZDSP_DMACOPY_ALIGN),
			      -EFBIG);
	}
	if (ZDSP_DMACOPY_ALIGN > 1) {
		zassert_equal(zdsp_dmacopy_start(&copy, target + 1, source, ZDSP_DMACOPY_ALIGN), -EINVAL);
		zassert_equal(zdsp_dmacopy_start(&copy, target, source + 1, ZDSP_DMACOPY_ALIGN), -EINVAL);
		zassert_equal(zdsp_dmacopy_start(&copy, target, source, ZDSP_DMACOPY_ALIGN + 1), -EINVAL);
	}
	zassert_equal(zdsp_dmacopy_start(&copy, target, source, 0), 0);
	zassert_equal(zdsp_dmacopy_wait(&copy, K_MSEC(100)), 0);
}

/* Never in internal RAM that the channel's driver handles: flash. */
static const uint8_t flash_block[ZDSP_DMACOPY_ALIGN * 64U] __aligned(64) = {1, 2, 3};

ZTEST(zdsp_kern, test_dmacopy_start_refuses_memory_outside_internal_ram)
{
	struct zdsp_dmacopy copy;

	if (!ZDSP_DMACOPY_ON_CHANNEL) {
		ztest_test_skip();
	}
	zassert_equal(zdsp_dmacopy_start(&copy, target, flash_block, sizeof(flash_block)), -EINVAL);
	zassert_equal(zdsp_dmacopy_start(&copy, (void *)flash_block, source, sizeof(flash_block)), -EINVAL);
	zassert_equal(zdsp_dmacopy_run(target, flash_block, sizeof(flash_block)), -EINVAL);
}

/* Copies below ZDSP_DMACOPY_MIN_BYTES are memcpy in start: done when start returns. */
ZTEST(zdsp_kern, test_dmacopy_below_min_bytes_is_done_in_start)
{
	struct zdsp_dmacopy copy;
	const size_t bytes = ROUND_UP(MAX(1U, ZDSP_DMACOPY_MIN_BYTES / 2U), ZDSP_DMACOPY_ALIGN);

	if (!ZDSP_DMACOPY_ON_CHANNEL || ZDSP_DMACOPY_MIN_BYTES == 0) {
		ztest_test_skip();
	}
	fill_source();
	memset(target, SENTINEL, sizeof(target));
	zassert_equal(zdsp_dmacopy_start(&copy, target + GUARD_BYTES, source + GUARD_BYTES, bytes), 0);
	zassert_mem_equal(target + GUARD_BYTES, source + GUARD_BYTES, bytes);
	zassert_equal(zdsp_dmacopy_wait(&copy, K_NO_WAIT), 0);
	zassert_equal(zdsp_dmacopy_wait(&copy, K_NO_WAIT), 0);
	zassert_equal(target[GUARD_BYTES + bytes], SENTINEL);
}

/* A copy waited for too short ends all the same: wait again, then once more for the same answer. */
ZTEST(zdsp_kern, test_dmacopy_wait_times_out_then_succeeds)
{
	struct zdsp_dmacopy copy;
	const size_t bytes = MIN(BUFFER_BYTES, zdsp_dmacopy_max_bytes());
	int first;

	fill_source();
	memset(target, SENTINEL, sizeof(target));
	zassert_equal(zdsp_dmacopy_start(&copy, target + GUARD_BYTES, source + GUARD_BYTES, bytes), 0);
	first = zdsp_dmacopy_wait(&copy, K_NO_WAIT);
	zassert_true(first == 0 || first == -EAGAIN, "first wait %d", first);
	zassert_equal(zdsp_dmacopy_wait(&copy, K_SECONDS(2)), 0);
	zassert_equal(zdsp_dmacopy_wait(&copy, K_NO_WAIT), 0);
	zassert_mem_equal(target + GUARD_BYTES, source + GUARD_BYTES, bytes);
}

/* An aborted copy frees the channel: the next copy works, and the aborted one reports -ECANCELED. */
ZTEST(zdsp_kern, test_dmacopy_abort_frees_the_channel)
{
	struct zdsp_dmacopy copy;
	const size_t bytes = MIN(BUFFER_BYTES, zdsp_dmacopy_max_bytes());
	const int expected = ZDSP_DMACOPY_ON_CHANNEL && bytes >= ZDSP_DMACOPY_MIN_BYTES ? -ECANCELED : 0;

	fill_source();
	zassert_equal(zdsp_dmacopy_start(&copy, target + GUARD_BYTES, source + GUARD_BYTES, bytes), 0);
	zassert_equal(zdsp_dmacopy_abort(&copy), 0);
	zassert_equal(zdsp_dmacopy_wait(&copy, K_NO_WAIT), expected);
	zassert_equal(zdsp_dmacopy_abort(&copy), 0);
	check_copy(bytes, 0, 0, false);
	check_copy(4096, 0, 0, true);
}

#define SECOND_BYTES 8192U
#define SECOND_STACK_BYTES 2048

static uint8_t second_source[SECOND_BYTES] __aligned(64);
static uint8_t second_target[SECOND_BYTES] __aligned(64);
static struct k_thread second_thread;
static K_THREAD_STACK_DEFINE(second_stack, SECOND_STACK_BYTES);
static int second_error;

static void second_copy(void *a, void *b, void *c)
{
	struct zdsp_dmacopy copy;

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	second_error = zdsp_dmacopy_start(&copy, second_target, second_source, SECOND_BYTES);
	if (second_error == 0) {
		second_error = zdsp_dmacopy_wait(&copy, K_SECONDS(2));
		if (second_error != 0) {
			zdsp_dmacopy_abort(&copy);
		}
	}
}

/* Two threads start at once: the second waits for the channel, both copies are right. */
ZTEST(zdsp_kern, test_dmacopy_two_threads_start_at_once)
{
	struct zdsp_dmacopy copy;
	const size_t bytes = MIN(BUFFER_BYTES, zdsp_dmacopy_max_bytes());

	fill_source();
	for (size_t k = 0; k < SECOND_BYTES; k++) {
		second_source[k] = (uint8_t)random_word();
	}
	memset(target, SENTINEL, sizeof(target));
	memset(second_target, SENTINEL, sizeof(second_target));
	zassert_equal(zdsp_dmacopy_start(&copy, target + GUARD_BYTES, source + GUARD_BYTES, bytes), 0);
	/* Higher priority than this thread: it runs at once, and meets the channel taken. */
	k_thread_create(&second_thread, second_stack, K_THREAD_STACK_SIZEOF(second_stack), second_copy, NULL, NULL,
			NULL, k_thread_priority_get(k_current_get()) - 1, 0, K_NO_WAIT);
	zassert_equal(zdsp_dmacopy_wait(&copy, K_SECONDS(2)), 0);
	zassert_equal(k_thread_join(&second_thread, K_SECONDS(5)), 0);
	zassert_equal(second_error, 0);
	zassert_mem_equal(target + GUARD_BYTES, source + GUARD_BYTES, bytes);
	zassert_mem_equal(second_target, second_source, SECOND_BYTES);
}

ZTEST(zdsp_kern, test_dmacopy_model_is_memcpy)
{
	struct zdsp_dmacopy copy;

	fill_source();
	memset(target, SENTINEL, sizeof(target));
	zassert_equal(zdsp_dmacopy_start_c(&copy, target + GUARD_BYTES, source + GUARD_BYTES, 1000), 0);
	zassert_equal(zdsp_dmacopy_wait_c(&copy, K_NO_WAIT), 0);
	zassert_mem_equal(target + GUARD_BYTES, source + GUARD_BYTES, 1000);
	zassert_equal(target[GUARD_BYTES + 1000], SENTINEL);
	zassert_equal(zdsp_dmacopy_run_c(target + GUARD_BYTES, source + GUARD_BYTES, 2000), 0);
	zassert_mem_equal(target + GUARD_BYTES, source + GUARD_BYTES, 2000);
	zassert_true(zdsp_dmacopy_max_bytes_c() >= BUFFER_BYTES);
}

static void *(*volatile memcpy_call)(void *, const void *, size_t) = memcpy;

/* The cycles of copying @p bytes @p repeats times by memcpy (@p by_dma false) or by the channel. */
static uint32_t timed_cycles(size_t bytes, uint32_t repeats, bool by_dma)
{
	const uint32_t begin = zsdr_cycles();

	for (uint32_t k = 0; k < repeats; k++) {
		if (by_dma) {
			zdsp_dmacopy_run(target + GUARD_BYTES, source + GUARD_BYTES, bytes);
		} else {
			memcpy_call(target + GUARD_BYTES, source + GUARD_BYTES, bytes);
		}
	}
	return zsdr_cycles() - begin;
}

static void report_throughput(size_t bytes)
{
	const uint32_t repeats = MAX(1U, TIMED_BYTES / bytes / 8U);
	/* A host's counter may not tick across a copy: no division by zero. */
	const uint32_t cpu = MAX(1U, timed_cycles(bytes, repeats, false));
	const uint32_t dma = MAX(1U, timed_cycles(bytes, repeats, true));
	const uint32_t total = repeats * (uint32_t)bytes;

	printk("zdsp_kern dmacopy_throughput bytes=%u memcpy=%u.%03u dma=%u.%03u bytes/cycle (%u and %u cycles per copy)\n",
	       (unsigned int)bytes, total / cpu, (uint32_t)((uint64_t)total * 1000U / cpu % 1000U), total / dma,
	       (uint32_t)((uint64_t)total * 1000U / dma % 1000U), cpu / repeats, dma / repeats);
}

ZTEST(zdsp_kern, test_dmacopy_throughput_and_break_even)
{
	static const size_t sizes[] = {16, 32, 64, 128, 256, 384, 512, 768, 1024, 1536, 2048, 4096, 8192, 16384,
				       32768, 65472};
	size_t break_even = 0;

	fill_source();
	for (size_t k = 0; k < ARRAY_SIZE(sizes); k++) {
		const size_t bytes = ROUND_UP(sizes[k], ZDSP_DMACOPY_ALIGN);
		const uint32_t repeats = MAX(1U, TIMED_BYTES / bytes / 8U);

		report_throughput(bytes);
		if (break_even == 0 && timed_cycles(bytes, repeats, true) < timed_cycles(bytes, repeats, false)) {
			break_even = bytes;
		}
	}
	printk("zdsp_kern dmacopy_wall_break_even_bytes=%u (first size of the sweep where a whole copy by the channel is faster than memcpy; 0: none)\n",
	       (unsigned int)break_even);
}

/*
 * The CPU's free time while a copy of @p bytes runs: from start's return until the copy ended, polled. Whether the
 * CPU's own cost of the channel (start and wait) is below memcpy's.
 */
static bool report_free_time(size_t bytes)
{
	struct zdsp_dmacopy copy;
	uint32_t start_cycles, free_cycles, wait_cycles, begin, memcpy_cycles;

	timed_cycles(bytes, 1, false);
	memcpy_cycles = timed_cycles(bytes, 1, false);
	begin = zsdr_cycles();
	zassert_equal(zdsp_dmacopy_start(&copy, target + GUARD_BYTES, source + GUARD_BYTES, bytes), 0);
	start_cycles = zsdr_cycles() - begin;
	begin = zsdr_cycles();
	while (k_sem_count_get(&copy.done) == 0U && zsdr_cycles() - begin < POLL_LIMIT_CYCLES) {
	}
	free_cycles = zsdr_cycles() - begin;
	if (k_sem_count_get(&copy.done) == 0U) {
		zdsp_dmacopy_abort(&copy);
		zassert_unreachable("the copy of %u bytes did not end", (unsigned int)bytes);
	}
	begin = zsdr_cycles();
	zassert_equal(zdsp_dmacopy_wait(&copy, K_NO_WAIT), 0);
	wait_cycles = zsdr_cycles() - begin;
	printk("zdsp_kern dmacopy_cpu_free bytes=%u start=%u free=%u wait=%u cycles, memcpy=%u cycles\n",
	       (unsigned int)bytes, start_cycles, free_cycles, wait_cycles, memcpy_cycles);
	return start_cycles + wait_cycles < memcpy_cycles;
}

ZTEST(zdsp_kern, test_dmacopy_cpu_free_time)
{
	static const size_t sizes[] = {256, 1024, 2048, 3072, 4096, 5120, 6144, 7168, 8192, 12288, 16384, 32768,
				       65472};
	size_t cheaper_from = 0;

	fill_source();
	/* The first copy pays for the channel's first use (clock, interrupt): not the figure. */
	report_free_time(1024);
	for (size_t k = 0; k < ARRAY_SIZE(sizes); k++) {
		const size_t bytes = MIN(ROUND_UP(sizes[k], ZDSP_DMACOPY_ALIGN), zdsp_dmacopy_max_bytes());

		if (report_free_time(bytes) && cheaper_from == 0) {
			cheaper_from = bytes;
		}
	}
	printk("zdsp_kern dmacopy_cpu_cost_break_even_bytes=%u (first size of the sweep where start and wait cost the CPU less than memcpy; 0: none)\n",
	       (unsigned int)cheaper_from);
}
