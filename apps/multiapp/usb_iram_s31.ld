/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ESP32-S31 web image: the USB NCM send path in IRAM. The sender hands each transfer to usbd_ep_enqueue, the dwc2
 * thread and interrupt arm the next one and the completion handler refills; run from the flash these cost instruction
 * cache misses in the turnaround between two transfers. Zephyr's own sources: placed from here, no macro in the fork.
 * RAMFUNC_SECTION: inside the SoC's iram0 text (default.ld).
 */
/* the sender's hand-over and the turnaround (a function per section: the whole files would not fit) */
*libdrivers__usb__udc.a:udc_dwc2.c.obj(.text.udc_dwc2_isr_handler .text.udc_dwc2_thread_0 .text.dwc2_tx_fifo_write
	.text.dwc2_handle_xfer_next .text.udc_dwc2_ep_enqueue .text.dwc2_prep_rx
	/* the same path with descriptor lists (CONFIG_UDC_DWC2_DESC_DMA) */
	.text.dwc2_desc_in_start .text.dwc2_desc_finish .text.dwc2_dma_buffer_ok_to_use*)
*libdrivers__usb__udc.a:udc_common.c.obj(.text.udc_submit_ep_event .text.udc_ep_enqueue)
*libsubsys__usb__device_next.a:usbd_endpoint.c.obj(.text.usbd_ep_enqueue)
*libsubsys__usb__device_next.a:usbd_cdc_ncm.c.obj(.text.usbd_cdc_ncm_request .text.usbd_cdc_ncm_send_frames
	.text.cdc_ncm_send .text.cdc_ncm_tx_kick* .text.usbd_cdc_ncm_tx_free .text.cdc_ncm_ntb_alloc* .text.cdc_ncm_out_start)
*liblib__net_buf.a:buf.c.obj(.text.net_buf_alloc_len .text.net_buf_unref)
