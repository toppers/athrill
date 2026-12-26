// A network card (virtio-net) with a 3D LiDAR at the other end of its cable: a device plugin for athrill-device.
//
//   ethernet@... { compatible = "hakoniwa,lidar-net"; reg; interrupts; local-mac-address; value-source = <&lidar>; };
//
// value-source is a hakoniwa,sensor-instance; the world may be of another machine. The card is virtio_net.c of
// athrill-device as it is, and this file has the cable (ethernet_link.h). The LiDAR sends the packets of a VLP-16
// (1206 bytes, UDP port 2368, broadcast): those of one turn, evenly over the next period. When it sends depends on
// virtual time only, so every run is the same.
// SPDX-License-Identifier: MIT
#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include <cstddef>

extern "C" {
#include "ethernet_link.h"
#include "models.h"
extern const AthrillDeviceModelOps athrill_device_virtio_net_model;
}

struct EthernetLink {
	const AthrillDeviceRangeScanOps *source = nullptr;
	void *source_instance = nullptr;
	uint64_t now_usec = 0;
	uint64_t period_usec = 100000;
	uint64_t delay_usec = 2000;
	uint64_t sequence = 0;
	bool has_scan = false;
	unsigned packet = 0;		// the next one of this turn
	unsigned packets = 0;
	uint16_t identification = 0;
	uint64_t scans = 0, sent = 0, missed = 0;
	uint64_t digest = UINT64_C(0xcbf29ce484222325);	// of all that was sent (FNV-1a)
	AthrillDeviceRangeScan scan{};
	std::vector<float> ranges;
};

namespace {
constexpr unsigned CHANNELS = 16;
constexpr unsigned BLOCKS = 12;
constexpr unsigned FIRINGS = BLOCKS * 2;	// directions in a packet
constexpr unsigned PAYLOAD = 1206;
constexpr unsigned HEADERS = 14 + 20 + 8;

EthernetLink *the_link;		// hands the link to ethernet_link_open() below, during connect()

void be16(uint8_t *at, unsigned value)
{
	at[0] = static_cast<uint8_t>(value >> 8U);
	at[1] = static_cast<uint8_t>(value);
}

void le16(uint8_t *at, unsigned value)
{
	at[0] = static_cast<uint8_t>(value);
	at[1] = static_cast<uint8_t>(value >> 8U);
}

// The order of a VLP-16's rays, -15, 1, -13, 3, ... 13, -1, 15 degrees, to the number from below
unsigned channel_of(unsigned laser)
{
	return laser % 2 == 0 ? laser / 2 : 8 + laser / 2;
}

unsigned distance_of(const EthernetLink &link, unsigned sample, unsigned channel)
{
	const float range = link.ranges[channel * link.scan.horizontal_count + sample];

	return std::isfinite(range) ? std::min(65535L, std::lround(range * 500.0F)) : 0;	// in 2 mm; 0: nothing
}

void fill_payload(const EthernetLink &link, uint8_t *data)
{
	const unsigned samples = link.scan.horizontal_count;
	const uint64_t start = link.scan.sample_time_ns / 1000 + link.packet * link.period_usec / link.packets;
	const unsigned stamp = static_cast<unsigned>(start % 3600000000ULL);

	for (unsigned block = 0; block < BLOCKS; block++) {
		uint8_t *at = data + block * 100;
		// The real one turns clockwise, seen from above, and a scan goes the other way round
		const unsigned turn = (link.packet * FIRINGS + block * 2) % samples;
		le16(at, 0xEEFF);
		le16(at + 2, turn * 36000 / samples);
		for (unsigned i = 0; i < 32; i++) {
			const unsigned step = (turn + i / CHANNELS) % samples;
			const unsigned distance = distance_of(link, (samples - step) % samples, channel_of(i % CHANNELS));
			le16(at + 4 + i * 3, distance);
			at[6 + i * 3] = distance == 0 ? 0 : 100;
		}
	}
	le16(data + 1200, stamp & 0xffffU);
	le16(data + 1202, stamp >> 16U);
	data[1204] = 0x37;		// the strongest return
	data[1205] = 0x22;		// VLP-16
}

void fill_headers(EthernetLink &link, uint8_t *frame)
{
	static const uint8_t source[6] = {0x60, 0x76, 0x88, 0, 0, 1};
	uint8_t *ip = frame + 14, *udp = frame + 34;
	unsigned sum = 0;

	std::memset(frame, 0xff, 6);
	std::memcpy(frame + 6, source, 6);
	be16(frame + 12, 0x0800);
	std::memset(ip, 0, 28);
	ip[0] = 0x45;
	be16(ip + 2, 28 + PAYLOAD);
	be16(ip + 4, link.identification++);
	ip[8] = 64;
	ip[9] = 17;
	const uint8_t from_to[8] = {192, 168, 1, 201, 255, 255, 255, 255};
	std::memcpy(ip + 12, from_to, 8);
	for (unsigned i = 0; i < 20; i += 2) {
		sum += static_cast<unsigned>(ip[i] << 8U) | ip[i + 1];
	}
	sum = (sum & 0xffffU) + (sum >> 16U);
	be16(ip + 10, ~(sum + (sum >> 16U)) & 0xffffU);
	be16(udp, 2368);
	be16(udp + 2, 2368);
	be16(udp + 4, 8 + PAYLOAD);	// checksum 0: none
}

bool next_scan(EthernetLink &link)
{
	while (link.now_usec >= (link.sequence + 1) * link.period_usec + link.delay_usec) {
		const int result = link.source->range_scan(link.source_instance, link.sequence, &link.scan, link.ranges.data(), static_cast<uint32_t>(link.ranges.size()));
		if (result == 0) {
			return false;
		}
		link.sequence++;
		if (result < 0 || link.scan.vertical_count != CHANNELS || link.scan.horizontal_count % FIRINGS != 0) {
			link.missed++;
			continue;
		}
		link.packets = link.scan.horizontal_count / FIRINGS;
		link.packet = 0;
		link.scans++;
		return true;
	}
	return false;
}
}

extern "C" EthernetLink *ethernet_link_open(uint32)
{
	return the_link;
}

extern "C" void ethernet_link_close(EthernetLink *link)
{
	if (link == nullptr) {
		return;
	}
	std::fprintf(stderr, "LIDAR3D: %" PRIu64 " scans, %" PRIu64 " packets, missed %" PRIu64 ", digest %016" PRIx64 "\n", link->scans, link->sent, link->missed, link->digest);
	delete link;
}

extern "C" std_bool ethernet_link_is_up(EthernetLink *)
{
	return TRUE;
}

extern "C" uint32 ethernet_link_receive(EthernetLink *link, uint8 frame[ETHERNET_FRAME_MAX])
{
	if (!link->has_scan) {
		link->has_scan = next_scan(*link);
	}
	// A scan starts at sequence (already the next one's) * period + delay
	if (!link->has_scan || link->now_usec < link->sequence * link->period_usec + link->delay_usec +
	    link->packet * link->period_usec / link->packets) {
		return 0;
	}
	fill_headers(*link, frame);
	fill_payload(*link, frame + HEADERS);
	link->sent++;
	for (unsigned i = 0; i < HEADERS + PAYLOAD; i++) {
		link->digest = (link->digest ^ frame[i]) * UINT64_C(0x100000001b3);
	}
	link->has_scan = ++link->packet < link->packets;
	return HEADERS + PAYLOAD;
}

extern "C" void ethernet_link_send(EthernetLink *, const uint8 *, uint32)
{
	// The LiDAR does not answer
}

namespace {
const AthrillDeviceModelOps &card = athrill_device_virtio_net_model;

struct Port {
	void *card = nullptr;
	EthernetLink *link = nullptr;
	uint64_t mhz = 0;
};

// When the card asks for the port of its cable, it gets this one
sint32 (*host_value)(void *, const char *, const char **);

sint32 lidar_value(void *target, const char *key, const char **value)
{
	if (std::strcmp(key, "DEVICE_CONFIG_ETHERNET_TCP_PORT") == 0) {
		*value = "1";
		return 0;
	}
	return host_value(target, key, value);
}

sint32 create(const AthrillDeviceCreateArgs *args, void **instance)
{
	static AthrillDeviceTargetOps target;
	AthrillDeviceCreateArgs own = *args;
	const uint64_t hz = args->target_ops->time_frequency_hz(args->target);
	auto *link = new EthernetLink;

	if (hz == 0 || hz % 1000000 != 0) {
		std::fprintf(stderr, "LIDAR3D: not a clock of whole MHz\n");
		return -1;
	}
	link->ranges.resize(65536);
	target = *args->target_ops;
	host_value = target.host_value;
	target.host_value = lidar_value;
	own.target_ops = &target;
	auto *port = new Port{nullptr, link, hz / 1000000};
	if (card.create(&own, &port->card) != 0) {
		return -1;
	}
	*instance = port;
	return 0;
}

void destroy(void *instance)
{
	auto *port = static_cast<Port *>(instance);

	card.destroy(port->card);
	delete port;
}

sint32 read(void *instance, uint64 address, uint32 size, uint64 *result)
{
	return card.mmio->read(static_cast<Port *>(instance)->card, address, size, result);
}

sint32 write(void *instance, uint64 address, uint32 size, uint64 data)
{
	return card.mmio->write(static_cast<Port *>(instance)->card, address, size, data);
}

sint32 connect(void *instance, const AthrillDeviceConnectArgs *args)
{
	auto *port = static_cast<Port *>(instance);

	if (args->resources->struct_size < offsetof(AthrillDeviceResourceOps, get_range_scan) + sizeof(args->resources->get_range_scan) ||
	    args->resources->get_range_scan(args->context, "value-source", &port->link->source, &port->link->source_instance) != 0) {
		std::fprintf(stderr, "LIDAR3D: value-source has no scans\n");
		return -1;
	}
	the_link = port->link;
	return card.connect(port->card, args);
}

sint32 reset(void *instance)
{
	return card.reset(static_cast<Port *>(instance)->card);
}

sint32 tick(void *instance, uint64 clock, AthrillDeviceTickResult *result)
{
	auto *port = static_cast<Port *>(instance);

	port->link->now_usec = clock / port->mhz;
	return card.tick(port->card, clock, result);
}

const AthrillDeviceMmioOps mmio = {
	ATHRILL_DEVICE_ABI_MAJOR, ATHRILL_DEVICE_ABI_MINOR, sizeof(AthrillDeviceMmioOps), read, write,
};
const AthrillDeviceModelOps model = {
	ATHRILL_DEVICE_ABI_MAJOR, ATHRILL_DEVICE_ABI_MINOR, sizeof(AthrillDeviceModelOps), "lidar-net", "1", nullptr,
	create, destroy, &mmio, nullptr, nullptr, nullptr, connect, reset, tick, nullptr, nullptr,
};
const char *const compatibles[] = {"hakoniwa,lidar-net"};
const AthrillDeviceModelRegistration models[] = {{compatibles, 1, &model}};
}

extern "C" __attribute__((visibility("default"))) const AthrillDevicePlugin athrill_device_plugin_v1 = {
	ATHRILL_DEVICE_PLUGIN_MAGIC, ATHRILL_DEVICE_ABI_MAJOR, ATHRILL_DEVICE_ABI_MINOR, sizeof(AthrillDevicePlugin),
	"lidar-net", "1", models, 1,
};
extern "C" __attribute__((visibility("default"))) const uint32 athrill_device_plugin_multi_instance_v1 = 1U;
