// Reads the 3D LiDAR (packets of a VLP-16, UDP port 2368) and publishes /points, and the vehicle's place as /tf.
//   points_node [n]   only every n-th direction
// SPDX-License-Identifier: MIT
#include <arpa/inet.h>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <geometry_msgs/msg/transform_stamped.hpp>
#include <memory>
#include <px4_msgs/msg/vehicle_attitude.hpp>
#include <px4_msgs/msg/vehicle_local_position.hpp>
#include <rclcpp/rclcpp.hpp>
#include <sensor_msgs/msg/point_cloud2.hpp>
#include <string>
#include <sys/socket.h>
#include <tf2_msgs/msg/tf_message.hpp>
#include <unistd.h>
#include <vector>

using px4_msgs::msg::VehicleAttitude;
using px4_msgs::msg::VehicleLocalPosition;

static constexpr unsigned PACKET = 1206;
static constexpr unsigned BLOCKS = 12;
static constexpr unsigned LASERS = 16;
static constexpr unsigned AZIMUTHS = 36000;
static constexpr unsigned POINT_BYTES = 12;	// x, y, z
static constexpr double LIDAR_X_M = 0.12;		// the LiDAR of PX4's x500_lidar_2d, from base_link
static constexpr double LIDAR_Z_M = 0.075;

struct Quaternion {
	double w, x, y, z;
};

static Quaternion operator*(const Quaternion &a, const Quaternion &b)
{
	return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
		a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}

static int open_lidar()
{
	const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
	const int size = 1 << 20;
	sockaddr_in address{};

	address.sin_family = AF_INET;
	address.sin_port = htons(2368);
	address.sin_addr.s_addr = INADDR_ANY;
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size));
	if (bind(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0) {
		std::perror("bind");
	}
	return fd;
}

static unsigned le16(const uint8_t *at)
{
	return static_cast<unsigned>(at[0]) | (static_cast<unsigned>(at[1]) << 8U);
}

class PointsNode : public rclcpp::Node
{
public:
	explicit PointsNode(unsigned skip) : Node("points_node"), fd_(open_lidar()), skip_(skip)
	{
		const auto qos = rclcpp::QoS(rclcpp::KeepLast(5)).best_effort().durability_volatile();

		for (unsigned laser = 0; laser < LASERS; laser++) {
			const double angle = (laser % 2 == 0 ? -15.0 + laser : laser) * M_PI / 180.0;
			cos_up_[laser] = static_cast<float>(std::cos(angle) * 0.002);
			sin_up_[laser] = static_cast<float>(std::sin(angle) * 0.002);
		}
		points_.reserve(LASERS * 1800 * 3);
		cloud_ = create_publisher<sensor_msgs::msg::PointCloud2>("/points", rclcpp::QoS(2).best_effort());
		tf_ = create_publisher<tf2_msgs::msg::TFMessage>("/tf", rclcpp::QoS(50));
		position_ = create_subscription<VehicleLocalPosition>("/fmu/out/vehicle_local_position_v1", qos,
			[this](VehicleLocalPosition::UniquePtr m) { position(*m); });
		attitude_ = create_subscription<VehicleAttitude>("/fmu/out/vehicle_attitude", qos,
			[this](VehicleAttitude::UniquePtr m) { q_ned_ = {m->q[0], m->q[1], m->q[2], m->q[3]}; });
		timer_ = create_wall_timer(std::chrono::milliseconds(10), [this] { read_packets(); });
	}
	~PointsNode() override
	{
		std::printf("points: %" PRIu64 " clouds, %" PRIu64 " packets, %" PRIu64 " bad, %" PRIu64 " lost\n", clouds_, packets_, bad_, lost_);
	}

private:
	void position(const VehicleLocalPosition &m)
	{
		if (m.xy_valid && m.z_valid) {
			north_ = m.x;
			east_ = m.y;
			down_ = m.z;
		}
	}
	void read_packets()
	{
		uint8_t data[2048];

		while (true) {
			const ssize_t size = recv(fd_, data, sizeof(data), 0);
			if (size < 0) {
				return;
			}
			packets_++;
			if ((size != PACKET) || (data[1205] != 0x22)) {
				bad_++;
				continue;
			}
			watch_time(data);
			for (unsigned block = 0; block < BLOCKS; block++) {
				add_block(data + block * 100);
			}
		}
	}
	// A gap between the times of two packets: some were lost
	void watch_time(const uint8_t *data)
	{
		const unsigned stamp = le16(data + 1200) | (le16(data + 1202) << 16U);

		if ((last_stamp_ != 0) && (step_ == 0)) {
			step_ = stamp - last_stamp_;
		}
		else if ((step_ != 0) && (stamp - last_stamp_ > step_ + step_ / 2)) {
			lost_ += (stamp - last_stamp_ + step_ / 2) / step_ - 1;
		}
		last_stamp_ = stamp;
	}
	void add_block(const uint8_t *block)
	{
		const unsigned azimuth = le16(block + 2);

		if (azimuth < last_azimuth_) {
			publish();		// a whole turn
			begin_turn();
		}
		const unsigned step = azimuth > last_azimuth_ ? azimuth - last_azimuth_ : 0;
		last_azimuth_ = azimuth;
		add_firing(block + 4, azimuth);
		if (step != 0) {
			add_firing(block + 4 + 3 * LASERS, azimuth + step / 2);
		}
	}
	void add_firing(const uint8_t *data, unsigned azimuth)
	{
		if (firing_++ % skip_ != 0) {
			return;
		}
		const float angle = static_cast<float>((azimuth % AZIMUTHS) * M_PI / 18000.0);
		const float ahead = std::cos(angle), left = -std::sin(angle);

		for (unsigned laser = 0; laser < LASERS; laser++) {
			const auto distance = static_cast<float>(le16(data + laser * 3));
			if (distance == 0.0F) {
				continue;
			}
			const float flat = distance * cos_up_[laser];
			points_.insert(points_.end(), {flat * ahead, flat * left, distance * sin_up_[laser]});
		}
	}
	static sensor_msgs::msg::PointField field(const char *name, unsigned offset)
	{
		sensor_msgs::msg::PointField f;

		f.name = name;
		f.offset = offset;
		f.datatype = sensor_msgs::msg::PointField::FLOAT32;
		f.count = 1;
		return f;
	}
	// When this turn started, and where the vehicle was
	void begin_turn()
	{
		start_ = {get_clock()->now(), north_, east_, down_, q_ned_};
	}
	void publish()
	{
		const auto stamp = start_.stamp;
		sensor_msgs::msg::PointCloud2 m;

		m.header.stamp = stamp;
		m.header.frame_id = "lidar";
		m.height = 1;
		m.width = static_cast<uint32_t>(points_.size() / 3);
		m.fields = {field("x", 0), field("y", 4), field("z", 8)};
		m.point_step = POINT_BYTES;
		m.row_step = m.width * POINT_BYTES;
		m.is_dense = true;
		m.data.resize(m.row_step);
		if (m.row_step != 0) {
			std::memcpy(m.data.data(), points_.data(), m.row_step);
		}
		points_.clear();
		publish_tf(stamp);
		if (clouds_++ % 20 == 0) {
			std::printf("cloud %" PRIu64 ": %u points, north %.2f east %.2f up %.2f m\n", clouds_ - 1, m.width, start_.north, start_.east, -start_.down);
		}
		cloud_->publish(m);
	}
	static geometry_msgs::msg::TransformStamped transform(const rclcpp::Time &stamp, const char *parent, const char *child,
		double x, double y, double z, const Quaternion &q)
	{
		geometry_msgs::msg::TransformStamped t;

		t.header.stamp = stamp;
		t.header.frame_id = parent;
		t.child_frame_id = child;
		t.transform.translation.x = x;
		t.transform.translation.y = y;
		t.transform.translation.z = z;
		t.transform.rotation.w = q.w;
		t.transform.rotation.x = q.x;
		t.transform.rotation.y = q.y;
		t.transform.rotation.z = q.z;
		return t;
	}
	// From PX4's axes (north-east-down, forward-right-down) to those of ROS (east-north-up, forward-left-up)
	void publish_tf(const rclcpp::Time &stamp)
	{
		const Quaternion ned_to_enu{0.0, M_SQRT1_2, M_SQRT1_2, 0.0};
		const Quaternion flu_to_frd{0.0, 1.0, 0.0, 0.0};
		tf2_msgs::msg::TFMessage m;

		m.transforms.push_back(transform(stamp, "map", "base_link", start_.east, start_.north, -start_.down,
			ned_to_enu * start_.q * flu_to_frd));
		m.transforms.push_back(transform(stamp, "base_link", "lidar", LIDAR_X_M, 0.0, LIDAR_Z_M, {1.0, 0.0, 0.0, 0.0}));
		tf_->publish(m);
	}

	int fd_;
	unsigned skip_;
	std::vector<float> points_;
	float cos_up_[LASERS] = {}, sin_up_[LASERS] = {};
	unsigned last_azimuth_ = 0, last_stamp_ = 0, step_ = 0, firing_ = 0;
	Quaternion q_ned_{1.0, 0.0, 0.0, 0.0};
	struct Start {
		rclcpp::Time stamp{0, 0, RCL_ROS_TIME};
		double north = 0.0, east = 0.0, down = 0.0;
		Quaternion q{1.0, 0.0, 0.0, 0.0};
	} start_;
	double north_ = 0.0, east_ = 0.0, down_ = 0.0;
	uint64_t clouds_ = 0, packets_ = 0, bad_ = 0, lost_ = 0;
	rclcpp::Publisher<sensor_msgs::msg::PointCloud2>::SharedPtr cloud_;
	rclcpp::Publisher<tf2_msgs::msg::TFMessage>::SharedPtr tf_;
	rclcpp::Subscription<VehicleLocalPosition>::SharedPtr position_;
	rclcpp::Subscription<VehicleAttitude>::SharedPtr attitude_;
	rclcpp::TimerBase::SharedPtr timer_;
};

int main(int argc, char **argv)
{
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	rclcpp::init(argc, argv);
	rclcpp::spin(std::make_shared<PointsNode>(argc < 2 ? 1U : static_cast<unsigned>(std::atoi(argv[1]))));
	rclcpp::shutdown();
	return 0;
}
