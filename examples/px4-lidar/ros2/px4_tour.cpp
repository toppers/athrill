// Tells PX4 to take off, and then flies it to the waypoints in offboard mode (goto_setpoint).
// The order is that of PX4's `commander takeoff`: take-off mode, accepted, arm, accepted.
// SPDX-License-Identifier: MIT
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <px4_msgs/msg/goto_setpoint.hpp>
#include <px4_msgs/msg/offboard_control_mode.hpp>
#include <px4_msgs/msg/vehicle_attitude.hpp>
#include <px4_msgs/msg/vehicle_command.hpp>
#include <px4_msgs/msg/vehicle_command_ack.hpp>
#include <px4_msgs/msg/vehicle_local_position.hpp>
#include <px4_msgs/msg/vehicle_status.hpp>
#include <rclcpp/rclcpp.hpp>
#include <string>

using px4_msgs::msg::GotoSetpoint;
using px4_msgs::msg::OffboardControlMode;
using px4_msgs::msg::VehicleAttitude;
using px4_msgs::msg::VehicleCommand;
using px4_msgs::msg::VehicleCommandAck;
using px4_msgs::msg::VehicleLocalPosition;
using px4_msgs::msg::VehicleStatus;

static constexpr double TARGET_M = 2.5;		// the default of PX4's MIS_TAKEOFF_ALT
static constexpr double TOLERANCE_M = 0.3;
static constexpr double HOLD_S = 2.0;
static constexpr double RETRY_S = 1.0;
static constexpr int MAX_TRIES = 5;

static constexpr double REACHED_M = 0.4;
static constexpr double SPEED_M_S = 3.0;
static constexpr double WARM_UP_S = 1.0;	// PX4 wants setpoints before it changes to offboard
static constexpr double GIVE_UP_S = 15.0;	// for each waypoint

struct Waypoint {
	double north, east, height;
};

// Between the walls of world.json.in. The gate is 5 m to the north
static constexpr Waypoint ROUTE[] = {
	{3.0, 0.0, 1.8}, {8.0, 0.0, 1.8}, {10.5, -5.0, 3.0}, {2.0, -7.5, 2.0}, {-6.0, -6.0, 3.0},
	{-7.0, 5.0, 1.8}, {2.0, 7.0, 3.5}, {0.0, 0.0, 2.5},
};
static constexpr size_t STOPS = sizeof(ROUTE) / sizeof(ROUTE[0]);

static double seconds()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// PX4 adds _v<number> to the topic of a message whose version is not 0.
template <typename Message>
static std::string topic(const char *name)
{
	const unsigned version = Message::MESSAGE_VERSION;

	return version == 0 ? std::string(name) : std::string(name) + "_v" + std::to_string(version);
}

class Px4Tour : public rclcpp::Node
{
public:
	Px4Tour() : Node("px4_tour")
	{
		const auto qos = rclcpp::QoS(rclcpp::KeepLast(20)).best_effort().durability_volatile();

		command_ = create_publisher<VehicleCommand>(topic<VehicleCommand>("/fmu/in/vehicle_command"), qos);
		mode_ = create_publisher<OffboardControlMode>("/fmu/in/offboard_control_mode", qos);
		goto_ = create_publisher<GotoSetpoint>(topic<GotoSetpoint>("/fmu/in/goto_setpoint"), qos);
		ack_ = create_subscription<VehicleCommandAck>(topic<VehicleCommandAck>("/fmu/out/vehicle_command_ack"), qos,
			[this](VehicleCommandAck::UniquePtr m) { on_ack(*m); });
		status_ = create_subscription<VehicleStatus>(topic<VehicleStatus>("/fmu/out/vehicle_status"), qos,
			[this](VehicleStatus::UniquePtr m) { on_status(*m); });
		position_ = create_subscription<VehicleLocalPosition>(
			topic<VehicleLocalPosition>("/fmu/out/vehicle_local_position"), qos,
			[this](VehicleLocalPosition::UniquePtr m) { on_position(*m); });
		attitude_ = create_subscription<VehicleAttitude>(topic<VehicleAttitude>("/fmu/out/vehicle_attitude"), qos,
			[this](VehicleAttitude::UniquePtr) { attitudes_++; });
		timer_ = create_wall_timer(std::chrono::milliseconds(50), [this] { step(); });
		std::printf("%.6f px4_tour is ready\n", seconds());
	}
	bool passed() const
	{
		return phase_ == Phase::done;
	}
	uint64_t attitudes() const
	{
		return attitudes_;
	}

private:
	enum class Phase { wait, takeoff, arm, climb, offboard, travel, done, failed };

	void on_status(const VehicleStatus &m)
	{
		if ((m.arming_state != arming_) || (m.nav_state != nav_) || (m.pre_flight_checks_pass != ready_)) {
			std::printf("%.6f status: arming %u, nav %u, checks %s\n", seconds(), m.arming_state, m.nav_state,
				m.pre_flight_checks_pass ? "pass" : "not yet");
		}
		arming_ = m.arming_state;
		nav_ = m.nav_state;
		ready_ = m.pre_flight_checks_pass;
	}
	void on_position(const VehicleLocalPosition &m)
	{
		const double now = seconds();

		position_valid_ = m.xy_valid && m.z_valid;
		if (phase_ == Phase::wait) {
			ground_ = m.z;
		}
		height_ = ground_ - m.z;
		north_ = m.x;
		east_ = m.y;
		if (((phase_ == Phase::climb) || (phase_ == Phase::travel)) && (now >= next_print_)) {
			std::printf("%.6f height %.3f m, x %.3f y %.3f, vz %.3f\n", now, height_, m.x, m.y, m.vz);
			next_print_ = now + 1.0;
		}
	}
	void on_ack(const VehicleCommandAck &m)
	{
		std::printf("%.6f ack: command %u, result %u\n", seconds(), m.command, m.result);
		if ((m.command != waiting_for_) || (m.result != VehicleCommandAck::VEHICLE_CMD_RESULT_ACCEPTED)) {
			return;		// step() sends it again after a while
		}
		waiting_for_ = 0;
		tries_ = 0;
		switch (phase_) {
		case Phase::takeoff:
			phase_ = Phase::arm;
			break;
		case Phase::arm:
			phase_ = Phase::climb;
			break;
		default:
			phase_ = Phase::travel;
			since_ = seconds();
			break;
		}
	}
	void send(uint32_t command, float param1, float param2)
	{
		const float none = std::numeric_limits<float>::quiet_NaN();
		VehicleCommand m;

		m.timestamp = static_cast<uint64_t>(get_clock()->now().nanoseconds() / 1000);
		m.command = command;
		m.param1 = param1;
		m.param2 = param2;
		m.param3 = m.param4 = m.param7 = none;
		m.param5 = m.param6 = std::numeric_limits<double>::quiet_NaN();
		m.target_system = m.source_system = 1;
		m.target_component = m.source_component = 1;
		m.from_external = true;
		command_->publish(m);
		waiting_for_ = command;
		sent_ = seconds();
		std::printf("%.6f send: command %u (try %d)\n", sent_, command, ++tries_);
	}
	// Without an answer, or when refused: again after 1 s, 5 times at most.
	void request(uint32_t command, float param1, float param2)
	{
		if ((waiting_for_ == command) && (seconds() - sent_ < RETRY_S)) {
			return;
		}
		if (tries_ >= MAX_TRIES) {
			std::printf("%.6f FAILED: command %u was not accepted\n", seconds(), command);
			phase_ = Phase::failed;
			rclcpp::shutdown();
			return;
		}
		send(command, param1, param2);
	}
	void watch_height()
	{
		if (std::fabs(height_ - TARGET_M) > TOLERANCE_M) {
			inside_since_ = -1.0;
			return;
		}
		if (inside_since_ < 0.0) {
			inside_since_ = seconds();
		}
		if (seconds() - inside_since_ >= HOLD_S) {
			std::printf("%.6f held %.3f m\n", seconds(), height_);
			phase_ = Phase::offboard;
			since_ = seconds();
		}
	}
	// To the next waypoint, with the nose in the direction of flight
	void send_goto()
	{
		const Waypoint &w = ROUTE[stop_];
		const uint64_t now = static_cast<uint64_t>(get_clock()->now().nanoseconds() / 1000);
		const double from_north = stop_ == 0 ? 0.0 : ROUTE[stop_ - 1].north;
		const double from_east = stop_ == 0 ? 0.0 : ROUTE[stop_ - 1].east;
		OffboardControlMode mode;
		GotoSetpoint m;

		mode.timestamp = now;
		mode.position = true;
		mode_->publish(mode);
		m.timestamp = now;
		m.position = {static_cast<float>(w.north), static_cast<float>(w.east), static_cast<float>(ground_ - w.height)};
		m.flag_control_heading = true;
		m.heading = static_cast<float>(std::atan2(w.east - from_east, w.north - from_north));
		m.flag_set_max_heading_rate = true;
		m.max_heading_rate = 0.9F;
		m.flag_set_max_horizontal_speed = true;
		m.max_horizontal_speed = static_cast<float>(SPEED_M_S);
		goto_->publish(m);
	}
	void travel()
	{
		const Waypoint &w = ROUTE[stop_];
		const double left = std::hypot(w.north - north_, w.east - east_, w.height - height_);

		send_goto();
		if (seconds() - since_ > GIVE_UP_S) {
			std::printf("%.6f FAILED: stop %zu not reached, %.2f m left\n", seconds(), stop_, left);
			phase_ = Phase::failed;
			rclcpp::shutdown();
			return;
		}
		if (left > REACHED_M) {
			return;
		}
		std::printf("%.6f stop %zu reached: north %.2f east %.2f height %.2f\n", seconds(), stop_, north_, east_, height_);
		since_ = seconds();
		if (++stop_ == STOPS) {
			std::printf("%.6f PASS: %zu stops\n", seconds(), STOPS);
			phase_ = Phase::done;
			rclcpp::shutdown();
		}
	}
	void step()
	{
		const float none = std::numeric_limits<float>::quiet_NaN();

		switch (phase_) {
		case Phase::wait:
			if (ready_ && position_valid_ && (command_->get_subscription_count() > 0)) {
				phase_ = Phase::takeoff;
			}
			break;
		case Phase::takeoff:
			request(VehicleCommand::VEHICLE_CMD_NAV_TAKEOFF, none, none);
			break;
		case Phase::arm:
			request(VehicleCommand::VEHICLE_CMD_COMPONENT_ARM_DISARM, VehicleCommand::ARMING_ACTION_ARM, 0.0F);
			break;
		case Phase::climb:
			watch_height();
			break;
		case Phase::offboard:
			send_goto();
			if (seconds() - since_ >= WARM_UP_S) {
				request(VehicleCommand::VEHICLE_CMD_DO_SET_MODE, 1.0F, 6.0F);	// 6: offboard
			}
			break;
		case Phase::travel:
			travel();
			break;
		case Phase::done:
		case Phase::failed:
			break;
		}
	}

	rclcpp::Publisher<VehicleCommand>::SharedPtr command_;
	rclcpp::Publisher<OffboardControlMode>::SharedPtr mode_;
	rclcpp::Publisher<GotoSetpoint>::SharedPtr goto_;
	rclcpp::Subscription<VehicleCommandAck>::SharedPtr ack_;
	rclcpp::Subscription<VehicleStatus>::SharedPtr status_;
	rclcpp::Subscription<VehicleLocalPosition>::SharedPtr position_;
	rclcpp::Subscription<VehicleAttitude>::SharedPtr attitude_;
	rclcpp::TimerBase::SharedPtr timer_;
	Phase phase_ = Phase::wait;
	uint32_t waiting_for_ = 0;
	int tries_ = 0;
	double sent_ = 0.0;
	double next_print_ = 0.0;
	double inside_since_ = -1.0;
	double ground_ = 0.0;
	double height_ = 0.0;
	double north_ = 0.0;
	double east_ = 0.0;
	double since_ = 0.0;
	size_t stop_ = 0;
	uint8_t arming_ = 0;
	uint8_t nav_ = 0;
	bool ready_ = false;
	bool position_valid_ = false;
	uint64_t attitudes_ = 0;
};

int main(int argc, char **argv)
{
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	rclcpp::init(argc, argv);
	const auto node = std::make_shared<Px4Tour>();
	rclcpp::spin(node);
	std::printf("attitude: %" PRIu64 " messages\n", node->attitudes());
	return node->passed() ? 0 : 1;
}
