#include "option/option.h"
#include "option/argument_parser.h"
#include "file.h"
#include <stdlib.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static CmdOptionType cmd_option;

static int cmd_atoi(char *arg, uint64 *out)
{
	char *endptr;
	long long ret64;
	/*
	 * 10進数チェック
	 */
	errno = 0;
	ret64 = strtoll((const char*)arg, &endptr, 10);
	if ((errno == 0) && (*endptr == '\0')) {
		*out = ret64;
		return 0;
	}
	return -1;
}

static int cmd_atoi32(char *arg, uint32 *out)
{
	char *endptr;
	uint32 ret32;
	/*
	 * 10進数チェック
	 */
	errno = 0;
	ret32 = strtol((const char*)arg, &endptr, 10);
	if ((errno == 0) && (*endptr == '\0')) {
		*out = ret32;
		return 0;
	}
	return -1;
}

static CmdOptionType *parse_args_impl(int argc, const char* argv[], CmdOptionType *options,
		ConsoleMode *console_mode, const char **console_path, const char **log_path, unsigned group_index)
{
	  const bool group = console_path != NULL;
	  FILE *errors = group ? stderr : stdout;
	  int opt;
	  ArgumentParserState parser;
	  static const ArgumentParserLongOption group_options[] = {
		  { "console", 1, 262 },
		  { "log", 1, 263 },
		  { "console-log", 1, 264 },
		  { NULL, 0, 0 }
	  };
	  static const ArgumentParserLongOption long_options[] = {
		  { "hakoniwa", 1, 256 },
		  { "pdudef", 1, 257 },
		  { "delta-usec", 1, 258 },
		  { "max-delay-usec", 1, 259 },
		  { "disable-conductor", 0, 260 },
		  { "real-sleep-msec", 1, 261 },
		  { NULL, 0, 0 }
	  };

	  options->fifocfgpath = NULL;
	  options->load_filepath = NULL;
	  options->is_binary_data = FALSE;
	  options->is_interaction = FALSE;
	  options->is_remote = FALSE;
	  options->gdb_port = 0;
	  options->timeout = group ? ULLONG_MAX : 0;
	  options->hakoniwa_asset_name = NULL;
	  options->hakoniwa_pdudef_path = NULL;
	  options->hakoniwa_delta_usec = 1000;
	  options->hakoniwa_max_delay_usec = 20000;
	  options->hakoniwa_disable_conductor = FALSE;
	  options->hakoniwa_real_sleep_msec = 0;
	  argument_parser_init(&parser);

	  while ((opt = argument_parser_next_long(&parser, argc, argv,
				group ? "bt:d:c:m:" : "irbt:p:d:c:m:g:",
				group ? group_options : long_options)) != -1) {
		  if (group && opt == '?') {
			  if (parser.error_option > 0 && parser.error_option < 256) {
				  fprintf(errors, "ERROR: machine group %u: invalid or unsupported option -%c\n",
					  group_index, parser.error_option);
			  }
			  else {
				  fprintf(errors, "ERROR: machine group %u: invalid or unsupported option %s\n",
					  group_index, argv[parser.index - 1]);
			  }
			  return NULL;
		  }
		  switch (opt) {
		  case 'i':
			options->is_interaction = TRUE;
	        break;
		  case 'r':
			options->is_remote = TRUE;
	        break;
	      case 'g':
#ifndef ATHRILL_ENABLE_GDB_RSP
			fprintf(errors, "error! -g is not supported by this target (built without ATHRILL_ENABLE_GDB_RSP)\n");
			return NULL;
#else
			if (cmd_atoi32((char *)parser.argument, &options->gdb_port) < 0 || options->gdb_port == 0 || options->gdb_port > 65535) {
				fprintf(errors, "error! -g %s (expected port 1..65535)\n", parser.argument);
				return NULL;
			}
			options->is_interaction = TRUE;
#endif
	        break;
	      case 'b':
		    options->is_binary_data = TRUE;
	        break;
	      case 't':
					if (cmd_atoi((char *)parser.argument, &options->timeout) < 0) {
							fprintf(errors, "error! -t %s\n", parser.argument);
						return NULL;
					}
	        break;
	      case 'c':
					if (cmd_atoi32((char *)parser.argument, &options->core_id_num) < 0) {
							fprintf(errors, "error! -c %s\n", parser.argument);
						return NULL;
					}
	        break;
	      case 'p':
			if (strlen(parser.argument) >= sizeof(options->buffer_fifopath)) {
				fprintf(errors, "ERROR: -p path is too long\n");
				return NULL;
			}
			memcpy(options->buffer_fifopath, parser.argument, strlen(parser.argument));
			options->buffer_fifopath[strlen(parser.argument)] = '\0';
	        options->fifocfgpath = options->buffer_fifopath;
	        break;
	      case 'm':
			if (strlen(parser.argument) >= sizeof(options->buffer_memfile)) {
				fprintf(errors, "ERROR: -m path is too long\n");
				return NULL;
			}
			memcpy(options->buffer_memfile, parser.argument, strlen(parser.argument));
			options->buffer_memfile[strlen(parser.argument)] = '\0';
	        options->memfilepath = options->buffer_memfile;
	        break;
	      case 'd':
			if (strlen(parser.argument) >= sizeof(options->buffer_devcfgpath)) {
				fprintf(errors, "ERROR: -d path is too long\n");
				return NULL;
			}
			memcpy(options->buffer_devcfgpath, parser.argument, strlen(parser.argument));
			options->buffer_devcfgpath[strlen(parser.argument)] = '\0';
	        options->devcfgpath = options->buffer_devcfgpath;
	        break;
		  case 256:
			options->hakoniwa_asset_name = (char *)parser.argument;
			break;
		  case 257:
			options->hakoniwa_pdudef_path = (char *)parser.argument;
			break;
		  case 258:
			if (cmd_atoi((char *)parser.argument, &options->hakoniwa_delta_usec) < 0 || options->hakoniwa_delta_usec == 0) {
				fprintf(errors, "error! --delta-usec %s\n", parser.argument);
				return NULL;
			}
			break;
		  case 259:
			if (cmd_atoi((char *)parser.argument, &options->hakoniwa_max_delay_usec) < 0 || options->hakoniwa_max_delay_usec == 0) {
				fprintf(errors, "error! --max-delay-usec %s\n", parser.argument);
				return NULL;
			}
			break;
		  case 260:
			options->hakoniwa_disable_conductor = TRUE;
			break;
		  case 261:
			if (cmd_atoi((char *)parser.argument, &options->hakoniwa_real_sleep_msec) < 0) {
				fprintf(errors, "error! --real-sleep-msec %s\n", parser.argument);
				return NULL;
			}
			break;
		  case 262:
			if (strcmp(parser.argument, "tcp") == 0) {
				*console_mode = CONSOLE_TCP;
				break;
			}
			if (strcmp(parser.argument, "stdio") != 0) {
				fprintf(errors, "ERROR: machine group %u: --console expects stdio or tcp; use --console-log for a file\n", group_index);
				return NULL;
			}
#ifdef _WIN32
			fprintf(errors, "ERROR: machine group %u: --console stdio requires POSIX\n", group_index);
			return NULL;
#else
			*console_mode = CONSOLE_STDIO;
#endif
			break;
		  case 264:
			*console_path = parser.argument;
			break;
		  case 263:
			*log_path = parser.argument;
			break;
	      default:
	        fprintf(errors, "parse_args:error! \'%c\' \'%c\'\n", opt, parser.error_option);
	        return NULL;
	    }
	  }
#ifdef ATHRILL_ENABLE_GDB_RSP
	  if (options->gdb_port != 0) {
		  if (options->core_id_num > 1) {
			  fprintf(errors, "error! -g currently supports one core only\n");
			  return NULL;
		  }
		  options->core_id_num = 1;
	  }
#endif
#if 0
	  fprintf(errors, "i = %d\n", options->is_interaction);
	  fprintf(errors, "b = %d\n", options->is_binary_data);
	  fprintf(errors, "t = %llu\n", options->timeout);
	  fprintf(errors, "p = %s\n", (options->fifocfgpath != NULL) ? options->fifocfgpath : "NULL");
#endif
		if (parser.index >= argc) {
			fprintf(errors, "ERROR: not found <load file>\n");
			return NULL;
		}
		if (group && parser.index + 1 != argc) {
			fprintf(errors, "ERROR: machine group %u: unexpected argument %s\n",
				group_index, argv[parser.index + 1]);
			return NULL;
		}
		if (strlen(argv[parser.index]) >= TOKEN_STRING_MAX_SIZE) {
			fprintf(errors, "ERROR: load file path is too long\n");
			return NULL;
		}
	  memcpy(options->load_file.filepath.str, argv[parser.index], strlen(argv[parser.index]));
	  options->load_file.filepath.str[strlen(argv[parser.index])] = '\0';
	  options->load_file.filepath.len = strlen(argv[parser.index]);
      options->load_filepath = (char *)options->load_file.filepath.str;

      if (file_load(&options->load_file) == FALSE) {
    	  return NULL;
      }

      if ((options->fifocfgpath != NULL) &&(file_exist(options->fifocfgpath) == FALSE)) {
		  fprintf(errors, "ERROR: not found fifo(%s)\n", options->fifocfgpath);
    	  return NULL;
      }
      if ((options->devcfgpath != NULL) &&(file_exist(options->devcfgpath) == FALSE)) {
		  fprintf(errors, "ERROR: not found devcfg(%s)\n", options->devcfgpath);
    	  return NULL;
      }
      if ((options->memfilepath != NULL) &&(file_exist(options->memfilepath) == FALSE)) {
		  fprintf(errors, "ERROR: not found memory.txt(%s)\n", options->memfilepath);
    	  return NULL;
      }

	  return options;
}

CmdOptionType *parse_args(int argc, const char* argv[])
{
	return parse_args_impl(argc, argv, &cmd_option, NULL, NULL, NULL, 0);
}

CmdOptionType *parse_machine_args(int argc, const char* argv[], CmdOptionType *options,
		ConsoleMode *console_mode, const char **console_path, const char **log_path, unsigned group_index)
{
	return parse_args_impl(argc, argv, options, console_mode, console_path, log_path, group_index);
}
