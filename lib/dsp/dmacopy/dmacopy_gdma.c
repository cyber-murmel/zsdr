/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The GDMA backend of module dmacopy (include/zdsp/dmacopy.h): a memory to memory transfer on one channel pair
 * of Zephyr's DMA driver (drivers/dma/dma_esp32_gdma.c), which builds the descriptors (at most
 * CONFIG_DMA_ESP32_MAX_DESCRIPTOR_NUM of 4092 bytes each), writes the source back from and invalidates the
 * destination in the data cache, and calls back from the receive channel's end-of-frame interrupt. The
 * callback gives the copy's semaphore and frees the channel, which one copy owns from start to its end (or to
 * its abort). Source and destination must be in internal RAM, whose cache handling the driver has right.
 */

#include <errno.h>

#include <esp_memory_utils.h>
#include <zephyr/device.h>
#include <zephyr/drivers/dma.h>
#include <zephyr/kernel.h>

#include <zdsp/dmacopy.h>

/* The driver's receive channel of the pair: the one that reports the end of the copy. */
#define RX_CHANNEL (2 * CONFIG_ZDSP_DMACOPY_PAIR)
#define DESCRIPTOR_BYTES 4092U
#define BURST_BYTES 16U

#if DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(dma_axi))
#define DMA_NODE DT_NODELABEL(dma_axi)
#else
#define DMA_NODE DT_NODELABEL(dma)
#endif

/* CONFIG_ZDSP_DMACOPY_PAIR must name a pair the controller has. */
BUILD_ASSERT(RX_CHANNEL + 1 < DT_PROP(DMA_NODE, dma_channels));

static const struct device *const dma_dev = DEVICE_DT_GET(DMA_NODE);
static K_SEM_DEFINE(channel_free, 1, 1);
/* The copy on the channel (NULL when it is free): the end of a copy, by interrupt or abort, is decided under the lock. */
static struct zdsp_dmacopy *running;
static struct k_spinlock running_lock;

static void end_of_copy(struct zdsp_dmacopy *copy, int status)
{
	copy->status = status;
	running = NULL;
	k_sem_give(&copy->done);
	k_sem_give(&channel_free);
}

/* Both channels of the pair call back: the transmit channel with 0 at its end, which only the receive end counts. */
static void channel_callback(const struct device *dev, void *user_data, uint32_t channel, int status)
{
	struct zdsp_dmacopy *copy = user_data;
	k_spinlock_key_t key = k_spin_lock(&running_lock);

	ARG_UNUSED(dev);
	if (status == DMA_STATUS_COMPLETE && channel == RX_CHANNEL && running == copy) {
		end_of_copy(copy, 0);
	}
	k_spin_unlock(&running_lock, key);
}

size_t zdsp_dmacopy_max_bytes(void)
{
	return ROUND_DOWN((size_t)CONFIG_DMA_ESP32_MAX_DESCRIPTOR_NUM * DESCRIPTOR_BYTES, ZDSP_DMACOPY_ALIGN);
}

static bool in_internal_ram(const void *address, size_t bytes)
{
	return esp_ptr_internal(address) && esp_ptr_dma_capable(address) &&
	       esp_ptr_internal((const uint8_t *)address + bytes - 1U) &&
	       esp_ptr_dma_capable((const uint8_t *)address + bytes - 1U);
}

/* Whether the channel (or the copy of start by memcpy, which takes the same) can do the copy. */
static bool usable(const void *dst, const void *src, size_t bytes)
{
	const bool aligned = (((uintptr_t)dst | (uintptr_t)src | bytes) & (ZDSP_DMACOPY_ALIGN - 1U)) == 0U;

	return aligned && (bytes == 0U || (in_internal_ram(dst, bytes) && in_internal_ram(src, bytes)));
}

static int configure_and_start(struct zdsp_dmacopy *copy, void *dst, const void *src, size_t bytes)
{
	const bool word_aligned = (((uintptr_t)dst | (uintptr_t)src | bytes) & 3U) == 0U;
	struct dma_block_config block = {
		.source_address = (uintptr_t)src,
		.dest_address = (uintptr_t)dst,
		.block_size = bytes,
	};
	struct dma_config config = {
		.channel_direction = MEMORY_TO_MEMORY,
		.source_data_size = 1,
		.dest_data_size = 1,
		.source_burst_length = word_aligned ? BURST_BYTES : 0,
		.dest_burst_length = word_aligned ? BURST_BYTES : 0,
		.block_count = 1,
		.head_block = &block,
		.user_data = copy,
		.dma_callback = channel_callback,
	};
	const int error = dma_config(dma_dev, RX_CHANNEL, &config);

	return error != 0 ? error : dma_start(dma_dev, RX_CHANNEL);
}

int zdsp_dmacopy_start(struct zdsp_dmacopy *copy, void *dst, const void *src, size_t bytes)
{
	int error;

	if (k_is_in_isr()) {
		return -EPERM;
	}
	if (bytes > zdsp_dmacopy_max_bytes()) {
		return -EFBIG;
	}
	if (!usable(dst, src, bytes)) {
		return -EINVAL;
	}
	k_sem_init(&copy->done, 0, 1);
	copy->status = 0;
	copy->ended = false;
	if (bytes == 0U || bytes < ZDSP_DMACOPY_MIN_BYTES) {
		memcpy(dst, src, bytes);
		k_sem_give(&copy->done);
		return 0;
	}
	if (k_sem_take(&channel_free, K_MSEC(CONFIG_ZDSP_DMACOPY_BUSY_MS)) != 0) {
		return -EBUSY;
	}
	K_SPINLOCK(&running_lock) {
		running = copy;
	}
	error = configure_and_start(copy, dst, src, bytes);
	if (error != 0) {
		K_SPINLOCK(&running_lock) {
			running = NULL;
		}
		k_sem_give(&channel_free);
	}
	return error;
}

int zdsp_dmacopy_wait(struct zdsp_dmacopy *copy, k_timeout_t timeout)
{
	if (!copy->ended) {
		if (k_sem_take(&copy->done, timeout) != 0) {
			return -EAGAIN;
		}
		copy->ended = true;
	}
	return copy->status;
}

int zdsp_dmacopy_abort(struct zdsp_dmacopy *copy)
{
	if (k_is_in_isr()) {
		return -EPERM;
	}
	K_SPINLOCK(&running_lock) {
		if (running == copy) {
			dma_stop(dma_dev, RX_CHANNEL);
			end_of_copy(copy, -ECANCELED);
		}
	}
	return 0;
}

int zdsp_dmacopy_run(void *dst, const void *src, size_t bytes)
{
	const size_t piece = zdsp_dmacopy_max_bytes();
	const size_t body = ROUND_DOWN(bytes, ZDSP_DMACOPY_ALIGN);
	struct zdsp_dmacopy copy;
	int error = (body == 0U || usable(dst, src, body)) ? 0 : -EINVAL;

	for (size_t done = 0; done < body && error == 0; done += piece) {
		error = zdsp_dmacopy_start(&copy, (uint8_t *)dst + done, (const uint8_t *)src + done,
					   MIN(piece, body - done));
		if (error == 0) {
			error = zdsp_dmacopy_wait(&copy, K_MSEC(CONFIG_ZDSP_DMACOPY_BUSY_MS));
		}
		if (error == -EAGAIN) {
			zdsp_dmacopy_abort(&copy);
			error = -ETIMEDOUT;
		}
	}
	if (error == 0) {
		memcpy((uint8_t *)dst + body, (const uint8_t *)src + body, bytes - body);
	}
	return error;
}
