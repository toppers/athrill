#include <iomanip>
#include <iostream>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "machine/athrill_machine.h"
#include "machine_cli.h"
#include "athrill_version.h"
#include "hakoniwa/athrill_hakoniwa.h"

extern "C" {
#include "front/parser/dbg_parser.h"
#include "cpu_control/dbg_cpu_control.h"
#include "cpu_control/dbg_cpu_callback.h"
#include "cpuemu_config.h"
#ifdef ATHRILL_ENABLE_GDB_RSP
#include "../debugger/rsp/gdb_rsp.h"
#endif
#include "cui/cui_ops.h"
#include "cui/stdio/cui_ops_stdio.h"
#include "cui/udp/cui_ops_udp.h"
#include "osdep.h"
#include "target/target_os_api.h"
#include "athrill_exdev_header.h"
#include "athrill_device.h"
}

#ifndef ATHRILL_TARGET_ARCH
#define ATHRILL_TARGET_ARCH "UNKNOWN"
#define ATHRILL_TARGET_VERSION "0.0.0"
#endif

static FILE *save_operation_fp = NULL;

static void load_cui_operation(void)
{
	DbgCmdExecutorType *res;
	char *filename;
	char buffer[1025];
	size_t len;

	Std_ReturnType err = cpuemu_get_devcfg_string("DEBUG_FUNC_OPLOG", &filename);
	if (err != STD_E_OK) {
		return;
	}
	save_operation_fp = fopen(filename, "a+");
	if (save_operation_fp == NULL) {
		std::cout << "ERROR: can not open oplog file " << filename << '\n';
		return;
	}
	while (TRUE) {
		if (fgets(buffer, sizeof(buffer), save_operation_fp) == NULL) {
			break;
		}
		len = strlen(buffer);
		if ((len > 0) && (buffer[len - 1] == '\n')) {
			buffer[--len] = '\0';
		}
		res = dbg_parse((uint8*)buffer, (uint32)len);

		if (res != NULL) {
			res->run(res);
		}
	}
	return;
}
static void save_cui_operation(const char* op)
{
	if (save_operation_fp == NULL) {
		return;
	}
	fprintf(save_operation_fp, "%s\n", op);
	fflush(save_operation_fp);
	return;
}

static void do_cui(void)
{
	DbgCmdExecutorType *res;
	std_bool is_dbgmode;
	char buffer[1025];
	int len;

	load_cui_operation();

	while (TRUE) {
		is_dbgmode = cpuctrl_is_debug_mode();
		std::cout << ((is_dbgmode == TRUE) ? "[DBG>" : "[CPU>");
		fflush(stdout);
retry:
		len = cui_getline(buffer, 1024);
		if (len < 0) {
			cui_close();
			target_os_api_sleep(1000);
			goto retry;
		}
		buffer[len] = '\0';
		res = dbg_parse((uint8*)buffer, (uint32)len);

		if (res != NULL) {
			res->result_ok = FALSE;
			res->run(res);
			if (res->result_ok == TRUE) {
				save_cui_operation((const char*)res->original_str);
			}
		}
	}
}

/*
 * コマンドオプション仕様
 * -i		インタラクションモード
 * 	・あり：インタラクションモード
 * 	・なし：バックグラウンド実行モード
 * -r(インタラクションモードのみ有効)
 * 	・あり：リモートモード
 * 	・なし：直接モード
 * -t<time>	終了時間(単位：clock)
 * 	・あり：終了時間
 * 	・なし：無制限
 * -b	入力ファイル形式
 * 	・あり：バイナリデータ
 * 	・なし：ELFファイル
 * -p<fifo config file path>
 * 	・あり：対抗ECUとの通信あり
 * 	・なし：シングルECU構成
 */
int main(int argc, const char *argv[])
{
	// Register the handle's destructor before any machine exit callbacks.
	static AthrillMachine::Handle machine;
	CmdOptionType *opt;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--test") == 0 || strncmp(argv[i], "--test=", 7) == 0
			|| strcmp(argv[i], "--record") == 0 || strncmp(argv[i], "--record=", 9) == 0
			|| strcmp(argv[i], "--jobs") == 0 || strncmp(argv[i], "--jobs=", 7) == 0
			|| strcmp(argv[i], "--only") == 0 || strncmp(argv[i], "--only=", 7) == 0
			|| strcmp(argv[i], "--junit") == 0 || strncmp(argv[i], "--junit=", 8) == 0) {
			return run_test_file(argc, argv);
		}
	}
	bool machine_group_seen = false;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--machine") == 0) {
			machine_group_seen = true;
		}
		if (strcmp(argv[i], "--console-port") == 0 || strncmp(argv[i], "--console-port=", 15) == 0) {
			if (!machine_groups_supported()) {
				std::cerr << "ERROR: --console-port requires ATHRILL_ENABLE_MULTI_INSTANCE=ON and ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE\n";
			}
			else if (machine_group_seen) {
				std::cerr << "ERROR: --console-port must precede the first --machine\n";
			}
			else if (!has_machine_groups(argc, argv)) {
				std::cerr << "ERROR: --console-port requires --machine\n";
			}
			else {
				continue;
			}
			return 1;
		}
	}
	if (has_machine_groups(argc, argv)) {
		return run_machine_groups(argc, argv);
	}
	for (int i = 1; i < argc; i++) {
		if ((strcmp(argv[i], "--hakoniwa") == 0
				|| strncmp(argv[i], "--hakoniwa=", 12) == 0)
				&& athrill_hakoniwa_is_enabled() == FALSE) {
			std::cerr << "athrill3 was built without Hakoniwa support (ATHRILL_ENABLE_HAKONIWA=OFF)\n";
			return 1;
		}
	}

	if (argc == 1) {
		std::cout << "Athrill is licensed under the TOPPERS License Agreement (http://www.toppers.jp/en/license.html).\n";
		std::cout << "ARCH:" << ATHRILL_TARGET_ARCH << " ADDRESS-BUS:" << ATHRILL_ADDRESS_WIDTH
			<< "-bit (VERSION CORE:" << ATHRILL_CORE_VERSION << " TARGET:" << ATHRILL_TARGET_VERSION << ")\n";
		std::cout << "DEVICE:magicno=0x" << std::hex << ATHRILL_EXTERNAL_DEVICE_MAGICNO << " version=0x" << ATHRILL_EXTERNAL_DEVICE_VERSION << std::dec << "\n\n";

		std::cout << "Usage:athrill -c<core num> -m <memory config file> [OPTION]... <load_file>\n";
		std::cout << ' ' << std::left << std::setw(30) << "-c" << std::right << " : set core num. if -c is not set, core num = 2.\n";
		std::cout << ' ' << std::left << std::setw(30) << "-i" << std::right << " : execute on the interaction mode. if -i is not set, execute on the background mode.\n";
		std::cout << ' ' << std::left << std::setw(30) << "-r" << std::right << " : execute on the remote mode. this option is valid on the interaction mode.\n";
#ifdef ATHRILL_ENABLE_GDB_RSP
		std::cout << ' ' << std::left << std::setw(30) << "-g<port>" << std::right << " : start the GDB remote serial protocol server (target-dependent).\n";
#endif
		std::cout << ' ' << std::left << std::setw(30) << "-t<timeout>" << std::right << " : set program end time using <timeout> clocks. this option is valid on the background mode.\n";
		std::cout << ' ' << std::left << std::setw(30) << "-m<memory config file>" << std::right << " : set athrill memory configuration. rom, ram region is configured on your system.\n";
		//printf(" %-30s : set communication path with an another emulator.\n", "-p<fifo config file>");
		std::cout << ' ' << std::left << std::setw(30) << "-d<device config file>" << std::right << " : set device parameter.\n";
		std::cout << ' ' << std::left << std::setw(30) << "--hakoniwa <asset_name>" << std::right << " : run as a Hakoniwa lockstep asset.\n";
		std::cout << ' ' << std::left << std::setw(30) << "--pdudef <pdudef.json>" << std::right << " : set the Hakoniwa PDU definition.\n";
		std::cout << ' ' << std::left << std::setw(30) << "--delta-usec <usec>" << std::right << " : set the conductor step (default: 1000).\n";
		std::cout << ' ' << std::left << std::setw(30) << "--max-delay-usec <usec>" << std::right << " : set conductor max delay (default: 20000).\n";
		std::cout << ' ' << std::left << std::setw(30) << "--disable-conductor" << std::right << " : use an external Hakoniwa conductor.\n";
		std::cout << ' ' << std::left << std::setw(30) << "--real-sleep-msec <msec>" << std::right << " : sleep <msec> of wall-clock time after every <msec> of simulated time (default: no sleep).\n";
		if (machine_groups_supported()) {
			std::cout << "Usage:athrill3 --test <file> [--record <file>] [--junit <file>] [--jobs <n>] [--only <name>]\n"
				"  Run a console test, optionally saving its record and JUnit result. Each option also accepts =.\n";
			std::cout << "Usage:athrill3 [--max-delay-usec <usec>] "
#ifndef _WIN32
				"[--console-port <port>] "
#endif
				"--machine [--cpu <module>] <options> [--machine ...]\n"
				"  Per machine: "
#ifndef _WIN32
				"[--console stdio|tcp] "
#endif
				"[--console-log <file>] [--log <file>] (see docs/multi-instance.md)\n";
		}
		return 0;
	}

	winsock_init();
#ifdef EXDEV_ENABLE
	(void)atexit(athrill_device_cleanup);
	osdep_install_terminate_handler(athrill_device_cleanup);
#else
	osdep_install_terminate_handler(NULL);
#endif

	opt = parse_args(argc, argv);
	if (opt == NULL) {
		return 1;
	}
	std::cout << "core id num=" << opt->core_id_num << '\n';
	std::cout << "address bus: " << ATHRILL_ADDRESS_WIDTH << "-bit\n";
	if (opt->hakoniwa_asset_name != NULL && opt->is_interaction == TRUE) {
		std::cerr << "-i is not supported together with --hakoniwa\n";
		return 1;
	}
	MachineError error;
	machine = AthrillMachine::create_process(*opt, error);
	if (machine == nullptr) {
		return error.exit_status;
	}
	AthrillMachine::set_terminate_machine(machine.get());

	if (opt->is_interaction == TRUE) {
#ifdef ATHRILL_ENABLE_GDB_RSP
		if (opt->gdb_port != 0) {
			/* CPU debug callbacks use the CUI output hooks even in GDB mode. */
			cui_ops_stdio_init();
			dbg_cpu_callback_set_gdb_mode(TRUE);
			machine->start_debugger();
			int rsp_result = gdb_rsp_run((uint16)opt->gdb_port);
			if (rsp_result < 0) {
				std::cerr << "GDB RSP server failed on port " << opt->gdb_port << "\n";
				return 1;
			}
			return 0;
		}
#endif
		if (opt->is_remote == TRUE) {
			uint32 athrill_listen_port = CPUEMU_CONFIG_CUI_EMULATOR_PORTNO;
			uint32 client_listen_port = CPUEMU_CONFIG_CUI_CLIENT_PORTNO;
			(void)cpuemu_get_devcfg_value("DEBUG_FUNC_REMOTE_ATHRILL_LISTEN_PORT_NO", &athrill_listen_port);
			(void)cpuemu_get_devcfg_value("DEBUG_FUNC_REMOTE_CLIENT_LISTEN_PORT_NO", &client_listen_port);
			cui_ops_udp_init((uint16)client_listen_port, (uint16)athrill_listen_port);
		}
		else {
			cui_ops_stdio_init();
		}

		machine->start_debugger();
		do_cui();
	}
	else {
		error = machine->start_background();
		if (error.code != MachineError::Code::none) {
			return error.exit_status;
		}
		machine->run();
	}

	return 0;
}
