
/*
 * The exchange with the firmware before its driver comes (included by pcie.c after "for the radio's driver"; step 14).
 *
 * The WCN7850's firmware, once it runs over MHI and its service is found, is not the driver's yet: it has an exchange with
 * its host first, as the driver Android runs for it (icnss2's ath12k) has it, and as the old tree's loader had it on this
 * phone, message by message (xnuloader/op13_wifi_mhi_runtime.inc: the reference this follows, and the bytes it sent):
 *
 *   its indications registered   (0x20)   which the firmware is to tell the host of: the memory it asks for, "memory
 *                                         ready", and "ready" (its FW_INIT_DONE, 0x38)
 *   the host's capabilities      (0x34)   one client, the board data and the M3 supported, the memory the platform has from
 *                                         the pool's start, the features and the links -- as Android's host says them
 *   the memory it asks for       (0x35 -> 0x36)
 *                                      it says what it wants (a few pieces, of its kinds), and each is given from the pool,
 *                                         zeroed, from the pool's 32nd MiB on (the driver's memory begins at its 64th)
 *   "memory ready"               (0x37)
 *   what it is                   (0x24)   the chip, the board, the SoC, its version
 *   its files                    (0x25, 0x3C, 0x5A, 0x44)
 *                                      the regulatory database and the board data in pieces; two images by their address in
 *                                         the pool (the PHY's and the auxiliary microcode); the trace configuration in pieces
 *   "ready"                      (0x38)   and then the driver may come.
 *
 * The messages are ath12k's own description of them (wlfw_ath12k.h, made by tools/mk-wlfw.py out of the driver's sources),
 * coded and decoded by the kernel's QMI helpers (board/qmi.c) -- as board/wlfw.c has the same exchange with the WCN6750's
 * firmware.  This is a stand-in for what the driver's qmi.c does on a phone whose loader has not done it: this
 * repository's ath12k was written for that order of things and skips the exchange for this chip.
 */
#include "wlfw_ath12k.h"

#define WLFW_TIMEOUT_MS        10000          /* for any answer, and for any word of the firmware's */
#define WLFW_CLIENT            0x4b4e454cu    /* "KNEL": the client the firmware is told it has (the loader's, Android's own: its four letters as a word) */
#define WLFW_CHUNK             6144           /* of a file in one request */
#define WLFW_MOST_SEGMENTS     3              /* the firmware asks for a few pieces; more are not given */
#define WLFW_SEGMENTS_AT       0x2000000u     /* of the pool: the firmware's own pieces from its 32nd MiB ... */
#define WLFW_SEGMENTS_END      0x4000000u     /* ... to before its 64th, less a page (where the driver's memory begins) */
#define WLFW_PHY_UCODE_AT      0x3100000u     /* of the pool: the images the firmware is told of by address, each within 1 MiB
                                                * (the loader's places: above the firmware's own pieces, below the driver's) */
#define WLFW_AUX_UCODE_AT      0x3200000u
#define WLFW_DDR_RANGE_AFTER   0x10000u        /* what the firmware is told the platform has from the pool's start: to where the
                                                * radio is told its addresses end (dma-limit), and 64 KiB more -- the aperture
                                                * Android's own host names, as the loader named it (0x18000000, 0x98010000); only
                                                * the pool is mapped */
#define WLFW_TRACE_CONFIG      0x44           /* the trace configuration's message: wifi/lx12's number, the loader's */
#define WLFW_TRACE_LARGEST     6167           /* ... and what its request may take (wifi/lx12's) */

static struct {
	struct qmi_handle handle;
	bool open;
	struct qmi_wlanfw_request_mem_ind_msg_v01 request;     /* what the firmware asked for */
	struct qmi_wlanfw_respond_mem_req_msg_v01 respond;    /* and what it was given */
	struct qmi_wlanfw_bdf_download_req_msg_v01 bdf;       /* a piece of a file */
	struct lx12_qdss_piece trace;                         /* a piece of the trace configuration */
	struct qmi_wlanfw_cap_resp_msg_v01 cap;               /* what the firmware said it is */
	uint32_t node, port;                                  /* its service, as the router told of it */
	bool told, mem_requested, mem_ready, ready;
	bool done;                                            /* the firmware said "ready": the driver may come */
} wlfw;

static int
wlfw_new_server(__unused struct qmi_handle *qmi, struct qmi_service *service)
{
	wlfw.node = service->node;
	wlfw.port = service->port;
	wlfw.told = true;
	say("pcie: %u: wlfw: the firmware's service %#x, version %u, instance %u, is at node %u port %u\n", step, service->service,
	    service->version, service->instance, service->node, service->port);
	return 0;                                     /* (kept) */
}

/* The firmware's words, from the thread that looks at the rings. */
static void
wlfw_mem_request(__unused struct qmi_handle *qmi, __unused struct sockaddr_qrtr *sq, __unused struct qmi_txn *txn, const void *decoded)
{
	memcpy(&wlfw.request, decoded, sizeof(wlfw.request));
	wlfw.mem_requested = true;
}

static void
wlfw_mem_ready(__unused struct qmi_handle *qmi, __unused struct sockaddr_qrtr *sq, __unused struct qmi_txn *txn,
    __unused const void *decoded)
{
	wlfw.mem_ready = true;
}

static void
wlfw_ready(__unused struct qmi_handle *qmi, __unused struct sockaddr_qrtr *sq, __unused struct qmi_txn *txn, __unused const void *decoded)
{
	wlfw.ready = true;
}

static const struct qmi_msg_handler wlfw_handlers[] = {
	{ .type = QMI_INDICATION, .msg_id = QMI_WLFW_REQUEST_MEM_IND_V01, .ei = qmi_wlanfw_request_mem_ind_msg_v01_ei,
	  .decoded_size = sizeof(struct qmi_wlanfw_request_mem_ind_msg_v01), .fn = wlfw_mem_request },
	/* (the two others carry nothing: their structures are empty, and a byte is made for them) */
	{ .type = QMI_INDICATION, .msg_id = QMI_WLFW_FW_MEM_READY_IND_V01, .ei = qmi_wlanfw_mem_ready_ind_msg_v01_ei,
	  .decoded_size = 1, .fn = wlfw_mem_ready },
	{ .type = QMI_INDICATION, .msg_id = QMI_WLFW_FW_READY_IND_V01, .ei = qmi_wlanfw_fw_ready_ind_msg_v01_ei,
	  .decoded_size = 1, .fn = wlfw_ready },
	{ },
};

static const struct qmi_ops wlfw_ops = { .new_server = wlfw_new_server };

/* Until the firmware says WHAT (its word comes on the link's thread meanwhile), or the time is over. */
static bool
wlfw_wait(volatile bool *flag, const char *what)
{
	uint64_t until = now_us() + WLFW_TIMEOUT_MS * 1000ull;

	while (!*flag && now_us() < until && !radio.failed) {
		sleep_us(1000);
	}
	if (!*flag) {
		say("pcie: %u: wlfw: the firmware does not say \"%s\" in %u ms%s\n", step, what, WLFW_TIMEOUT_MS, radio.failed ?
		    " (it gave up)" : "");
	}
	return *flag;
}

/* One request to the firmware's service, and its reply waited for: 0 when the firmware took it, -1 when it refused it or did
 * not answer (said either way; QUIET: the taking of it is not said). */
static int
wlfw_ask(bool quiet, const char *what, int message, size_t largest, const struct qmi_elem_info *ei, const void *request,
    const struct qmi_elem_info *reply_ei, void *reply)
{
	struct sockaddr_qrtr server = { AF_QIPCRTR, wlfw.node, wlfw.port };
	const struct qmi_response_type_v01 *result = reply;    /* every reply's first: its result and its error */
	struct qmi_txn txn;
	uint64_t began = now_us();
	int decoded;

	decoded = qmi_txn_init(&wlfw.handle, &txn, reply_ei, reply);
	if (decoded >= 0) {
		decoded = qmi_send_request(&wlfw.handle, &server, &txn, message, largest, ei, request);
		if (decoded >= 0) {
			decoded = darwin_qmi_txn_wait_ms(&txn, WLFW_TIMEOUT_MS);
		} else {
			qmi_txn_cancel(&txn);
		}
	}
	if (decoded < 0) {
		say("pcie: %u: wlfw: %s (message %#x): NOT ANSWERED (%d) in %llu ms\n", step, what, message, decoded, (now_us() - began) / 1000);
		return -1;
	}
	if (result->result != QMI_RESULT_SUCCESS_V01 || !quiet) {
		say("pcie: %u: wlfw: %s (message %#x): %s in %llu ms (result %u, error %u)\n", step, what, message,
		    result->result == QMI_RESULT_SUCCESS_V01 ? "TAKEN" : "REFUSED", (now_us() - began) / 1000, result->result,
		    result->error);
	}
	return result->result == QMI_RESULT_SUCCESS_V01 ? 0 : -1;
}

/* Its indications registered. Asked again once the files are in, it is answered with the firmware's state (its bitmap). */
static bool
wlfw_indications(const char *when)
{
	static struct qmi_wlanfw_ind_register_req_msg_v01 told;
	static struct qmi_wlanfw_ind_register_resp_msg_v01 reply;

	bzero(&told, sizeof(told));
	bzero(&reply, sizeof(reply));
	told.client_id_valid = 1;
	told.client_id = WLFW_CLIENT;
	told.request_mem_enable_valid = told.request_mem_enable = 1;
	told.fw_mem_ready_enable_valid = told.fw_mem_ready_enable = 1;
	told.fw_init_done_enable_valid = told.fw_init_done_enable = 1;
	if (wlfw_ask(false, when, QMI_WLANFW_IND_REGISTER_REQ_V01, QMI_WLANFW_IND_REGISTER_REQ_MSG_V01_MAX_LEN,
	    qmi_wlanfw_ind_register_req_msg_v01_ei, &told, qmi_wlanfw_ind_register_resp_msg_v01_ei, &reply) != 0) {
		return false;
	}
	if (reply.fw_status_valid) {
		say("pcie: %u: wlfw: the firmware's state as it then tells of it: %#llx\n", step, (unsigned long long)reply.fw_status);
	}
	return true;
}

/* What the host can do, as Android's host for this radio says it. */
static bool
wlfw_host_cap(void)
{
	static struct qmi_wlanfw_host_cap_req_msg_v01 host;
	static struct qmi_wlanfw_host_cap_resp_msg_v01 reply;

	bzero(&host, sizeof(host));
	bzero(&reply, sizeof(reply));
	host.num_clients_valid = 1;
	host.num_clients = 1;
	host.bdf_support_valid = host.bdf_support = 1;
	host.m3_support_valid = host.m3_support = 1;
	host.m3_cache_support_valid = host.m3_cache_support = 1;
	host.cal_done_valid = 1;                           /* (said, and no: the calibration is the firmware's to do) */
	host.ddr_range_valid = 1;
	host.ddr_range[0].start = P->dma[0];
	host.ddr_range[0].size = P->dma_limit != 0 ? P->dma_limit + WLFW_DDR_RANGE_AFTER - P->dma[0] : P->dma[1];
	host.host_build_type_valid = 1;
	host.host_build_type = (enum qmi_wlanfw_host_build_type)2;   /* as Android's own host says it (no CNSS2_DEBUG build) */
	host.feature_list_valid = 1;
	host.feature_list = 1ull << CNSS_AUX_UC_SUPPORT_V01;
	host.mlo_capable_valid = 1;
	host.mlo_capable = 1;
	host.mlo_chip_id_valid = 1;
	host.mlo_chip_id = 0;
	host.mlo_group_id_valid = 1;
	host.mlo_group_id = 0;
	host.max_mlo_peer_valid = 1;
	host.max_mlo_peer = 32;
	host.mlo_num_chips_valid = 1;
	host.mlo_num_chips = 1;
	host.mlo_chip_info_valid = 1;
	host.mlo_chip_info[0].chip_id = 0;
	host.mlo_chip_info[0].num_local_links = 2;
	host.mlo_chip_info[0].hw_link_id[0] = 0;
	host.mlo_chip_info[0].hw_link_id[1] = 1;
	host.mlo_chip_info[0].valid_mlo_link_id[0] = 1;
	host.mlo_chip_info[0].valid_mlo_link_id[1] = 1;
	return wlfw_ask(false, "the host's capabilities told", QMI_WLANFW_HOST_CAP_REQ_V01, QMI_WLANFW_HOST_CAP_REQ_MSG_V01_MAX_LEN,
	    qmi_wlanfw_host_cap_req_msg_v01_ei, &host, qmi_wlanfw_host_cap_resp_msg_v01_ei, &reply) == 0;
}

/* The pieces the firmware asked for, each given from the pool, zeroed, where a piece of its size has its own alignment (as
 * the loader placed them: the whole request placed before the firmware is told of any of it). */
static bool
wlfw_memory(void)
{
	static struct qmi_wlanfw_respond_mem_resp_msg_v01 reply;
	uint32_t count = wlfw.request.mem_seg_len;
	uint64_t at = WLFW_SEGMENTS_AT;
	bool placed = true;

	bzero(&wlfw.respond, sizeof(wlfw.respond));
	bzero(&reply, sizeof(reply));
	if (count == 0 || count > WLFW_MOST_SEGMENTS) {
		say("pcie: %u: wlfw: the firmware asks for %u pieces of memory, where this gives at most %u\n", step, count, WLFW_MOST_SEGMENTS);
		return false;
	}
	for (uint32_t i = 0; i < count; i++) {
		const struct qmi_wlanfw_mem_seg_s_v01 *segment = &wlfw.request.mem_seg[i];
		uint64_t align = 4096;

		while (align < segment->size) {
			align <<= 1;
		}
		at = (at + align - 1) & ~(align - 1);
		if ((segment->type != QMI_WLANFW_MEM_TYPE_DDR_V01 && segment->type != QMI_WLANFW_MEM_CAL_V01 && segment->type != 11) ||
		    segment->size == 0 || segment->mem_cfg_len != 0 || at > WLFW_SEGMENTS_END - 4096 ||
		    segment->size > WLFW_SEGMENTS_END - 4096 - at) {
			/* (the loader's kinds: DDR, the calibration's, and the firmware's 11; and nothing to place inside a piece) */
			say("pcie: %u: wlfw: the firmware's piece %u (kind %u, %#x bytes, %u places inside it) is not given: %s\n", step, i,
			    segment->type, segment->size, segment->mem_cfg_len, segment->size == 0 ? "nothing" :
			    at > WLFW_SEGMENTS_END - 4096 || segment->size > WLFW_SEGMENTS_END - 4096 - at ? "the pool has not the room before its 64th MiB" :
			    "not a kind this gives");
			placed = false;
			continue;
		}
		wlfw.respond.mem_seg[i].addr = P->dma[0] + at;
		wlfw.respond.mem_seg[i].size = segment->size;
		wlfw.respond.mem_seg[i].type = segment->type;
		wlfw.respond.mem_seg[i].restore = 0;
		memset((void *)(uintptr_t)(space.pool + at), 0, segment->size);
		say("pcie: %u: wlfw: the firmware's piece %u: kind %u, %#x bytes at %#llx\n", step, i, segment->type, segment->size,
		    (unsigned long long)wlfw.respond.mem_seg[i].addr);
		at += segment->size;
	}
	if (!placed) {
		return false;
	}
	wlfw.respond.mem_seg_len = count;
	return wlfw_ask(false, "the memory it asked for given", QMI_WLANFW_RESPOND_MEM_REQ_V01, QMI_WLANFW_RESPOND_MEM_REQ_MSG_V01_MAX_LEN,
	    qmi_wlanfw_respond_mem_req_msg_v01_ei, &wlfw.respond, qmi_wlanfw_respond_mem_resp_msg_v01_ei, &reply) == 0;
}

/* A file of the small image given to the firmware in pieces, as its BDF download: WHAT said once; the board's number the
 * firmware gave of itself (0xff where it gave none, as the driver takes it). */
static bool
wlfw_file(const char *what, const uint8_t *data, uint64_t size, uint32_t board, uint32_t type)
{
	static struct qmi_wlanfw_bdf_download_resp_msg_v01 reply;
	uint64_t at = 0;
	uint32_t remaining = (uint32_t)size;
	unsigned segment = 0;

	if (size == 0 || size > UINT32_MAX) {
		say("pcie: %u: wlfw: %s: %#llx bytes: not a file this gives\n", step, what, (unsigned long long)size);
		return false;
	}
	while (remaining != 0) {
		uint32_t bytes = remaining > WLFW_CHUNK ? WLFW_CHUNK : remaining;

		bzero(&wlfw.bdf, sizeof(wlfw.bdf));
		bzero(&reply, sizeof(reply));
		wlfw.bdf.valid = 1;
		wlfw.bdf.file_id_valid = 1;
		wlfw.bdf.file_id = board;
		wlfw.bdf.total_size_valid = 1;
		wlfw.bdf.total_size = remaining;             /* what is left, as the native request has it */
		wlfw.bdf.seg_id_valid = 1;
		wlfw.bdf.seg_id = segment;
		wlfw.bdf.data_valid = 1;
		wlfw.bdf.data_len = bytes;
		memcpy(wlfw.bdf.data, data + at, bytes);
		wlfw.bdf.end_valid = 1;
		wlfw.bdf.end = bytes == remaining;
		wlfw.bdf.bdf_type_valid = 1;
		wlfw.bdf.bdf_type = type;
		if (wlfw_ask(true, what, QMI_WLANFW_BDF_DOWNLOAD_REQ_V01, QMI_WLANFW_BDF_DOWNLOAD_REQ_MSG_V01_MAX_LEN,
		    qmi_wlanfw_bdf_download_req_msg_v01_ei, &wlfw.bdf, qmi_wlanfw_bdf_download_resp_msg_v01_ei, &reply) != 0) {
			say("pcie: %u: wlfw: %s: stopped at its piece %u\n", step, what, segment);
			return false;
		}
		at += bytes;
		remaining -= bytes;
		segment++;
	}
	say("pcie: %u: wlfw: %s: %#llx bytes in %u pieces, taken\n", step, what, (unsigned long long)size, segment);
	return true;
}

/*
 * A file of the small image's fw/ by its name -- the radio's board data, its regulatory database, its microcodes and its trace
 * configuration --: the kernel's reader of what is in memory (drivers/board/firmware.c), as the WCN6750's path reads the radio's
 * calibration (drivers/net/wifi_files.c).
 */
static const uint8_t *
radio_file(const char *name, uint64_t *size)
{
	return darwin_image_file("fw", name, size, NULL);
}

/* An image of the small image the firmware is told of by its address (the shape of both messages: an address and a size):
 * its bytes copied into the pool at AT, and the firmware told where. */
static bool
wlfw_image(const char *what, const char *file, int message, size_t largest, const struct qmi_elem_info *ei, uint32_t at)
{
	static struct qmi_wlanfw_m3_info_resp_msg_v01 reply;   /* (both answers are a result and an error, nothing more) */
	struct {
		uint64_t addr;
		uint32_t size;
	} told;
	uint64_t size = 0;
	const uint8_t *data = radio_file(file, &size);

	bzero(&reply, sizeof(reply));
	if (data == NULL) {
		say("pcie: %u: wlfw: no fw/%s in the image: the firmware is not told of it\n", step, file);
		return false;
	}
	if (size == 0 || size > 0x100000u) {
		say("pcie: %u: wlfw: fw/%s is %#llx bytes: not an image this gives (a MiB at most)\n", step, file, (unsigned long long)size);
		return false;
	}
	memcpy((void *)(uintptr_t)(space.pool + at), data, size);
	told.addr = P->dma[0] + at;
	told.size = (uint32_t)size;
	if (wlfw_ask(false, what, message, largest, ei, &told, qmi_wlanfw_m3_info_resp_msg_v01_ei, &reply) != 0) {
		return false;
	}
	say("pcie: %u: wlfw: fw/%s: %#llx bytes at %#llx\n", step, file, (unsigned long long)size, (unsigned long long)told.addr);
	return true;
}

/* The trace configuration, in pieces as the native request has it. */
static bool
wlfw_trace(const uint8_t *data, uint64_t size)
{
	static struct qmi_wlanfw_m3_info_resp_msg_v01 reply;
	uint64_t at = 0;
	uint32_t remaining = (uint32_t)size;
	unsigned segment = 0;

	if (size == 0 || size > UINT32_MAX) {
		return false;
	}
	while (remaining != 0) {
		uint32_t bytes = remaining > WLFW_CHUNK ? WLFW_CHUNK : remaining;

		bzero(&wlfw.trace, sizeof(wlfw.trace));
		bzero(&reply, sizeof(reply));
		wlfw.trace.total_size_valid = 1;
		wlfw.trace.total_size = remaining;
		wlfw.trace.seg_id_valid = 1;
		wlfw.trace.seg_id = segment;
		wlfw.trace.data_valid = 1;
		wlfw.trace.data_len = bytes;
		memcpy(wlfw.trace.data, data + at, bytes);
		wlfw.trace.end_valid = 1;
		wlfw.trace.end = bytes == remaining;
		if (wlfw_ask(true, "the trace configuration", WLFW_TRACE_CONFIG, WLFW_TRACE_LARGEST, lx12_qdss_ei, &wlfw.trace,
		    qmi_wlanfw_m3_info_resp_msg_v01_ei, &reply) != 0) {
			say("pcie: %u: wlfw: the trace configuration: stopped at its piece %u\n", step, segment);
			return false;
		}
		at += bytes;
		remaining -= bytes;
		segment++;
	}
	say("pcie: %u: wlfw: the trace configuration: %#llx bytes in %u pieces, taken\n", step, (unsigned long long)size, segment);
	return true;
}

/* ---- the firmware's dump, when it dies in the exchange ------------------------------------------------------------------- */
/*
 * A firmware that dies writes its dump where step 11 told it to -- the pool after the host's own --, and BHIe's reception
 * says when it is written.  What it left is said here for whoever reads the log of the run: the pieces as the device left
 * them, how much of each place is words, and the words themselves -- runs of the printable --, the places richest in them
 * first (and not endless: the log of a run has its room).  wlfw_dump=0: none of it said.
 */
#define WLFW_DUMP_WORDS         2000            /* of them said, at most */
#define WLFW_DUMP_SHORTEST      12              /* of the bytes of a word */
#define WLFW_DUMP_LONGEST       160             /* of a word's bytes said: what is longer is cut */
#define WLFW_DUMP_BLOCK         0x10000u        /* what a place is: the dump is counted, and its words said, a place at a time */
#define WLFW_DUMP_PLACES        (MHI_DUMP_BYTES / WLFW_DUMP_BLOCK)
#define WLFW_DUMP_PER_PLACE     250             /* of them said of a place, at most */
#define WLFW_DUMP_WAIT_MS       5000            /* how long the reception is given to end */

static bool
wlfw_word_byte(uint8_t c)
{
	return (c >= 0x20 && c < 0x7f) || c == '\t';
}

static void
wlfw_dump(void)
{
	const uint8_t *bytes = (const uint8_t *)(uintptr_t)(space.pool + MHI_HOST_BYTES);
	const uint64_t *vectors = (const uint64_t *)(uintptr_t)(space.pool + P->dma[1] - 4096 + 0x100);
	uint16_t fullest[WLFW_DUMP_PLACES], words_of[WLFW_DUMP_PLACES];
	uint32_t status = peek(&bar0, radio.bhie + MHI_BHIE_RXVECSTATUS);
	uint64_t began = now_us();
	unsigned words = 0, at_text = 0;
	char hex[3 * 16 + 1], text[32 * 6 + 1];

	while ((status >> 30) < 2 && now_us() - began < WLFW_DUMP_WAIT_MS * 1000ull) {
		sleep_us(1000);
		status = peek(&bar0, radio.bhie + MHI_BHIE_RXVECSTATUS);
	}
	say("pcie: %u: wlfw: THE FIRMWARE DIED: BHIe's reception of its dump says %#x after %llu ms: %s\n", step, status,
	    (now_us() - began) / 1000, (status >> 30) == 2 ? "written whole" : (status >> 30) == 3 ? "stopped on an error" :
	    "not written to its end");
	for (unsigned i = 0; i < MHI_DUMP_PIECES; i++) {
		hex[0] = 0;
		for (unsigned j = 0; j < 16 && i * MHI_BOOT_BYTES + j < MHI_DUMP_BYTES; j++) {
			snprintf(hex + 3 * j, 4, "%02x ", bytes[i * MHI_BOOT_BYTES + j]);
		}
		say("pcie: %u: wlfw: dump: piece %u: %#llx bytes at %#llx as the device left it; its first bytes: %s\n", step, i,
		    (unsigned long long)vectors[2 * i + 1], (unsigned long long)vectors[2 * i], hex);
	}
	/* how much of each place is words; the places with the most of them first */
	for (unsigned i = 0; i < WLFW_DUMP_PLACES; i++) {
		unsigned count = 0;

		for (unsigned j = 0; j < WLFW_DUMP_BLOCK; j++) {
			count += wlfw_word_byte(bytes[i * WLFW_DUMP_BLOCK + j]) != 0;
		}
		words_of[i] = (uint16_t)MIN(count, 0xffffu);
		fullest[i] = (uint16_t)i;
	}
	for (unsigned i = 1; i < WLFW_DUMP_PLACES; i++) {
		uint16_t place = fullest[i];

		for (unsigned j = i; j > 0 && words_of[fullest[j - 1]] < words_of[place]; j--) {
			fullest[j] = fullest[j - 1];
			fullest[j - 1] = place;
		}
	}
	for (unsigned i = 0; i < WLFW_DUMP_PLACES; i++) {
		at_text += (unsigned)snprintf(text + at_text, sizeof(text) - at_text, "%s%u", i % 32 == 0 ? (i ? " | " : "") : " ",
		    words_of[i]);
		if (i % 32 == 31 || i == WLFW_DUMP_PLACES - 1) {
			say("pcie: %u: wlfw: dump: the bytes of words in each place of %#x, from the dump's start%s: %s\n", step,
			    WLFW_DUMP_BLOCK, i >= 32 ? " (gone on)" : "", text);
			at_text = 0;
		}
	}
	for (unsigned f = 0; f < WLFW_DUMP_PLACES && words_of[fullest[f]] >= WLFW_DUMP_SHORTEST && words < WLFW_DUMP_WORDS; f++) {
		unsigned place = fullest[f], said = 0, at = place * WLFW_DUMP_BLOCK, end = at + WLFW_DUMP_BLOCK;

		while (at < end && said < WLFW_DUMP_PER_PLACE && words < WLFW_DUMP_WORDS) {
			unsigned from = at;

			while (at < end && wlfw_word_byte(bytes[at])) {
				at++;
			}
			if (at - from >= WLFW_DUMP_SHORTEST) {
				say("pcie: %u: wlfw: dump: %#07x: %.*s%s\n", step, from, (int)MIN(at - from, WLFW_DUMP_LONGEST),
				    (const char *)bytes + from, at - from > WLFW_DUMP_LONGEST ? "..." : "");
				said++;
				words++;
			}
			at++;
		}
	}
	say("pcie: %u: wlfw: dump: %u words said\n", step, words);
}

/* The exchange's handle, when the run ends: closed in order while the link is up (its port's going is told to the firmware). */
static void
wlfw_stop(void)
{
	if (wlfw.open && !leaving) {
		wlfw.open = false;
		qmi_handle_release(&wlfw.handle);
		say("pcie: wlfw: the handle of the exchange is closed\n");
	}
}

/* 14 */
static bool
step_exchange(void)
{
	static struct qmi_wlanfw_cap_req_msg_v01 nothing;
	static uint32_t dump = 1;                            /* wlfw_dump */
	static bool read;
	const uint8_t *regdb, *board, *phy, *aux, *trace;
	uint64_t regdb_bytes, board_bytes, phy_bytes, aux_bytes, trace_bytes;
	uint32_t board_id;
	int error;

	announce("the exchange with the firmware before its driver comes: its indications registered, the host's capabilities told, "
	    "the memory it asks for given from the pool, then what it is, its regulatory database and board data, its two "
	    "microcodes and its trace configuration, until it says it is ready");
	if (!darwin_pcie_ready()) {
		say("pcie: %u: the firmware's service is not the kernel's to talk to: step 13 comes first\n", step);
		return false;
	}
	regdb = radio_file(radio_files.regdb, &regdb_bytes);
	board = radio_file(radio_files.board_data, &board_bytes);
	if (regdb == NULL || board == NULL) {
		say("pcie: %u: the firmware's files are not in the small image: fw/%s%s%s: put them into fw-wifi/ and run "
		    "tools/ios-build.sh fw\n", step, radio_files.regdb, regdb == NULL && board == NULL ? " and " : "", radio_files.board_data);
		return false;
	}
	phy = radio_files.phy_ucode != NULL ? radio_file(radio_files.phy_ucode, &phy_bytes) : NULL;
	aux = radio_files.aux_ucode != NULL ? radio_file(radio_files.aux_ucode, &aux_bytes) : NULL;
	trace = radio_files.trace_config != NULL ? radio_file(radio_files.trace_config, &trace_bytes) : NULL;
	say("pcie: %u: the firmware's files: fw/%s (%#llx bytes), fw/%s (%#llx bytes), %s (%#llx bytes), %s (%#llx bytes), "
	    "%s (%#llx bytes)\n", step, radio_files.regdb, (unsigned long long)regdb_bytes, radio_files.board_data, (unsigned long long)board_bytes,
	    radio_files.phy_ucode != NULL ? radio_files.phy_ucode : "no microcode of the PHY named", phy != NULL ? (unsigned long long)phy_bytes : 0,
	    radio_files.aux_ucode != NULL ? radio_files.aux_ucode : "no auxiliary microcode named", aux != NULL ? (unsigned long long)aux_bytes : 0,
	    radio_files.trace_config != NULL ? radio_files.trace_config : "no trace configuration named", trace != NULL ? (unsigned long long)trace_bytes : 0);

	bzero(&wlfw, sizeof(wlfw));
	error = qmi_handle_init(&wlfw.handle, DARWIN_QRTR_MAX, &wlfw_ops, wlfw_handlers);
	if (error < 0) {
		say("pcie: %u: wlfw: no handle (%d)\n", step, error);
		return false;
	}
	wlfw.open = true;
	error = qmi_add_lookup(&wlfw.handle, MHI_WLAN_SERVICE, 1, 1);
	if (error < 0 || !wlfw_wait(&wlfw.told, "where its service is")) {
		say("pcie: %u: wlfw: the firmware's service is not told of the handle (%d)\n", step, error);
		goto refused;
	}

	if (!read) {
		PE_parse_boot_argn("wlfw_dump", &dump, sizeof(dump));
		read = true;
	}

	if (!wlfw_indications("its indications registered") || !wlfw_host_cap()) {
		goto refused;
	}
	/* the memory it asks for, from the pool, until it says it is ready */
	if (!wlfw_wait(&wlfw.mem_requested, "what memory it asks for") || !wlfw_memory() ||
	    !wlfw_wait(&wlfw.mem_ready, "\"memory ready\"")) {
		goto refused;
	}
	/* what it is */
	bzero(&wlfw.cap, sizeof(wlfw.cap));
	bzero(&nothing, sizeof(nothing));
	if (wlfw_ask(false, "asked what it is", QMI_WLANFW_CAP_REQ_V01, QMI_WLANFW_CAP_REQ_MSG_V01_MAX_LEN, qmi_wlanfw_cap_req_msg_v01_ei,
	    &nothing, qmi_wlanfw_cap_resp_msg_v01_ei, &wlfw.cap) != 0) {
		goto refused;
	}
	say("pcie: %u: wlfw: the firmware says it is: chip %#x of family %#x%s, board %#x%s, SoC %#x%s; version %#x, built "
	    "\"%s\"%s; %u macs%s; %#x mV%s\n", step, wlfw.cap.chip_info_valid ? wlfw.cap.chip_info.chip_id : 0,
	    wlfw.cap.chip_info_valid ? wlfw.cap.chip_info.chip_family : 0, wlfw.cap.chip_info_valid ? "" : " (not said)",
	    wlfw.cap.board_info_valid ? wlfw.cap.board_info.board_id : 0, wlfw.cap.board_info_valid ? "" : " (not said)",
	    wlfw.cap.soc_info_valid ? wlfw.cap.soc_info.soc_id : 0, wlfw.cap.soc_info_valid ? "" : " (not said)",
	    wlfw.cap.fw_version_info_valid ? wlfw.cap.fw_version_info.fw_version : 0,
	    wlfw.cap.fw_version_info_valid ? wlfw.cap.fw_version_info.fw_build_timestamp : "",
	    wlfw.cap.fw_version_info_valid ? "" : " (not said)", wlfw.cap.num_macs_valid ? wlfw.cap.num_macs : 0,
	    wlfw.cap.num_macs_valid ? "" : " (not said)", wlfw.cap.voltage_mv_valid ? wlfw.cap.voltage_mv : 0,
	    wlfw.cap.voltage_mv_valid ? "" : " (not said)");
	board_id = wlfw.cap.board_info_valid ? wlfw.cap.board_info.board_id : 0xffu;

	/* its files: the regulatory database, the board data, the two microcodes, the trace configuration */
	if (!wlfw_file("the regulatory database", regdb, regdb_bytes, board_id, ATH12K_QMI_BDF_TYPE_REGDB) ||
	    !wlfw_file("the board data", board, board_bytes, board_id, ATH12K_QMI_BDF_TYPE_ELF)) {
		goto refused;
	}
	if (phy != NULL && !wlfw_image("the PHY's microcode", radio_files.phy_ucode, QMI_WLANFW_M3_INFO_REQ_V01, QMI_WLANFW_M3_INFO_REQ_MSG_V01_MAX_MSG_LEN,
	    qmi_wlanfw_m3_info_req_msg_v01_ei, WLFW_PHY_UCODE_AT)) {
		goto refused;
	}
	if (aux != NULL && !wlfw_image("the auxiliary microcode", radio_files.aux_ucode, QMI_WLANFW_AUX_UC_INFO_REQ_V01, QMI_WLANFW_AUX_UC_INFO_REQ_MSG_V01_MAX_MSG_LEN,
	    qmi_wlanfw_aux_uc_info_req_msg_v01_ei, WLFW_AUX_UCODE_AT)) {
		goto refused;
	}
	if (trace != NULL && !wlfw_trace(trace, trace_bytes)) {
		goto refused;
	}
	/* and "ready": asked of its indications again meanwhile, as the loader did, to hear its state */
	if (!wlfw_indications("its indications registered again") || !wlfw_wait(&wlfw.ready, "\"ready\"")) {
		goto refused;
	}
	wlfw.done = true;
	say("pcie: %u: wlfw: THE FIRMWARE IS READY: its exchange before its driver is over (EE %u, state %#x, %llu events handled)\n",
	    step, radio.ee, radio.state, radio.serviced);
	return true;
refused:
	say("pcie: %u: wlfw: the exchange is not gone through: the firmware is not the driver's yet\n", step);
	if (radio.ee == MHI_HOST_EE_RDDM && dump != 0) {
		wlfw_dump();                             /* it died on the way: what it left */
	}
	wlfw_stop();
	return false;
}

