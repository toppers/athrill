#include "athrill_machine_program.h"
#include "cpu.h"
#include "bus.h"
#include "cpu_control/dbg_cpu_callback.h"
#include "cpu_control/dbg_cpu_thread_control.h"
#include "cpu_control/dbg_cpu_control.h"
#include "cpuemu_ops.h"
#include "cui/cui_ops.h"
#include "symbol_ops.h"
#include "file_address_mapping.h"

static std_bool dbg_cpu_callback_gdb_mode = FALSE;

void dbg_cpu_callback_set_gdb_mode(std_bool enabled)
{
	dbg_cpu_callback_gdb_mode = enabled;
}

void dbg_notify_cpu_clock_supply_start_from(SymbolState *symbols, const TargetCoreType *core)
{
	CoreIdType core_id;
	bool need_stop = FALSE;
	AthrillAddrType pc = cpu_get_pc(core);
	bool is_debug_mode;


	is_debug_mode = cpuctrl_is_debug_mode();

	core_id = cpu_get_core_id(core);
	if ((cpuctrl_is_force_debug_mode() == FALSE) && (dbg_cpu_debug_mode_get(core_id) == FALSE)) {
		return;
	}
	/*
	 * cont timeout check
	 * break point check
	 * debug mode check
	 */
	if (cpuctrl_is_timeout_cont_clocks(core_id) == TRUE) {
		need_stop = TRUE;
		if (dbg_cpu_callback_gdb_mode == FALSE) printf("\nCONT TIMEOUT\n");
		//printf("[DBG>");
	}
	else if ((cpuctrl_is_break_point(pc) == TRUE)) {
		 AthrillAddrType funcaddr;
		 int funcid;
		 need_stop = TRUE;
		 funcid = symbol_pc2funcid_from(symbols, pc, &funcaddr);
		 if (funcid >= 0) {
			 if (dbg_cpu_callback_gdb_mode == FALSE) printf("\nHIT break:0x%" ATHRILL_ADDR_HEX_FORMAT " %s(+0x%" ATHRILL_ADDR_HEX_FORMAT ")\n", pc, symbol_funcid2funcname_from(symbols, funcid), pc - funcaddr);
		 }
		 else {
			 if (dbg_cpu_callback_gdb_mode == FALSE) printf("\nHIT break:0x%" ATHRILL_ADDR_HEX_FORMAT "\n", pc);
		 }

	}
	else if (is_debug_mode == TRUE) {
		need_stop = TRUE;
	}

	if (need_stop == TRUE) {
		if (dbg_cpu_callback_gdb_mode == FALSE) {
			ValueFileType value;
			Std_ReturnType err = file_address_mapping_get(pc, &value);
			dbg_cpu_control_print_source(pc);
			if (err == STD_E_OK) {
				CUI_PRINTF((CPU_PRINT_BUF(), CPU_PRINT_BUF_LEN(), "%s %u\n", value.file, value.line));
			}
			else {
				CUI_PRINTF((CPU_PRINT_BUF(), CPU_PRINT_BUF_LEN(), "OK\n"));
			}
		}
		//fflush(stdout);
		//CUI_PRINTF((CPU_PRINT_BUF(), CPU_PRINT_BUF_LEN(), "core[%u].pc = 0x%x\n", cpu_get_core_id(core), pc));
		cpuctrl_set_current_debugged_core(cpu_get_core_id(core));
		cpuctrl_set_debug_mode(TRUE);
		dbg_log_sync();
		/*
		 * return コマンド実行時の一時的なブレークポイントを削除する．
		 */
		cpuctrl_del_all_break(BREAK_POINT_TYPE_ONLY_ONCE);
		cputhr_control_cpu_wait();
	}
	return;
}

void dbg_notify_cpu_clock_supply_start(const TargetCoreType *core)
{
	dbg_notify_cpu_clock_supply_start_from(athrill_current_program()->symbols, core);
}

void dbg_notify_cpu_clock_supply_end_from(SymbolState *symbols, const TargetCoreType *core, const DbgCpuCallbackFuncEnableType *enable_dbg)
{
	AthrillAddrType pc = cpu_get_pc(core);
	uint32 sp = cpu_get_sp(core);
	BusAccessType type;
	uint32 size;
	AthrillAddrType access_addr;
	bool need_stop = FALSE;

	/*
	 * call callback
	 */
	if (enable_dbg->enable_ft == TRUE) {
		cpuctrl_set_func_log_trace_from(symbols, core->core_id, pc, sp);
	}
	if (enable_dbg->enable_prof == TRUE) {
		cpuctrl_profile_collect_from(symbols, core->core_id, pc);
	}
	if (enable_dbg->enable_bt == TRUE) {
		cpuctrl_set_stack_pointer_from(symbols, sp);
	}
	if (enable_dbg->enable_watch == TRUE) {
		/*
		 * data watch check
		 */
		while (TRUE) {
			int inx;
			Std_ReturnType err;
			uint32 last_data;

			err = bus_access_get_log(&type, &size, &access_addr, &last_data);
			if (err != STD_E_OK) {
				break;
			}
			if (type == BUS_ACCESS_TYPE_READ) {
				inx = cpuctrl_is_break_read_access_from(symbols, access_addr, size);
				if (inx >= 0) {
					need_stop = TRUE;
					printf("\nore%d HIT watch data : read access : [%u] 0x%" ATHRILL_ADDR_HEX_FORMAT " 0x%x %u\n", core->core_id, inx, access_addr, last_data, size);
				}
			}
			else if (type == BUS_ACCESS_TYPE_WRITE) {
				inx = cpuctrl_is_break_write_access_from(symbols, access_addr, size);
				if (inx >= 0) {
					need_stop = TRUE;
					printf("\ncore%d HIT watch data : write access : [%u] 0x%" ATHRILL_ADDR_HEX_FORMAT " 0x%x %u\n", core->core_id, inx, access_addr, last_data, size);
				}
			}
		}

		if (need_stop == TRUE) {
			cpuctrl_set_debug_mode(TRUE);
		}
	}

	return;
}

void dbg_notify_cpu_clock_supply_end(const TargetCoreType *core, const DbgCpuCallbackFuncEnableType *enable_dbg)
{
	dbg_notify_cpu_clock_supply_end_from(athrill_current_program()->symbols, core, enable_dbg);
}
