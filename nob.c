#include <stdio.h>
#include <stdint.h>

#define NOB_IMPLEMENTATION
#include "nob.h"

#define BUILD_FOLDER "./build"
#define VENDOR_FOLDER "./vendor"

#define streq(a, b) (strcmp(a, b) == 0)

typedef uint8_t Comp_Unit_Flags;
enum Comp_Unit_Flags {
  COMP_UNIT_FLAG_DEBUG_INFO   = 1 << 0,
  COMP_UNIT_FLAG_COMPILE_ONLY = 1 << 1,
  COMP_UNIT_FLAG_FSANITIZE    = 1 << 2,
  COMP_UNIT_FLAG_OPTIMIZE     = 1 << 3,
};

typedef struct {
  const char *output_path;
  const char *input_paths[5];
  size_t input_paths_count;
  uint8_t flags;
} Comp_Unit;

#define comp_unit_add_input(unit, path)\
(unit)->input_paths[(assert((unit)->input_paths_count < ARRAY_LEN((unit)->input_paths)), (unit)->input_paths_count++)] = path

bool build_demanded = false;

void usage(const char *program) {
  printf("Usage: %s [..FLAGS] [<command>]\n", program);
  printf("Flags:\n", program);
  printf("    -B        ---        Force building of program\n", program);
  printf("    -g        ---        Build with debug information\n", program);
  printf("Commands:\n", program);
  printf("    run        ---       Execute program after compiling\n", program);
  printf("    install    ---       Force building of program\n", program);
  printf("    help       ---       Display this help message\n", program);
}

const char *get_git_tree_status(Cmd *cmd, String_Builder *sb);
const char *get_git_commit_hash(Cmd *cmd, String_Builder *sb);
const char *get_git_branch(Cmd *cmd, String_Builder *sb);
const char *get_time_utc(void);

bool build_if_needed(Cmd *cmd, Comp_Unit *unit) {
  static String_Builder sb = {0};
  sb.count = 0;
  size_t save_point = temp_save();

  bool result = true;
  if (build_demanded || needs_rebuild(unit->output_path, unit->input_paths, unit->input_paths_count)) {
    const char *git_commit_hash = get_git_commit_hash(cmd, &sb);
    const char *git_branch      = get_git_branch(cmd, &sb);
    const char *git_tree_status = get_git_tree_status(cmd, &sb);
    const char *utc_build_time  = get_time_utc();

    cmd_append(cmd, "cc");
    cmd_append(cmd, "-Wall", "-Wextra", "-pedantic");
    bool compile_only = unit->flags & COMP_UNIT_FLAG_COMPILE_ONLY;
    if (unit->flags & COMP_UNIT_FLAG_DEBUG_INFO) cmd_append(cmd, "-ggdb");
    if (unit->flags & COMP_UNIT_FLAG_FSANITIZE)  cmd_append(cmd, "-fsanitize=address,undefined");
    if (unit->flags & COMP_UNIT_FLAG_OPTIMIZE)   cmd_append(cmd, "-O3");
    cmd_append(cmd, temp_sprintf("-DGIT_COMMIT=\"%s\"", git_commit_hash));
    cmd_append(cmd, temp_sprintf("-DGIT_BRANCH=\"%s\"", git_branch));
    cmd_append(cmd, temp_sprintf("-DGIT_STATUS=\"%s\"", git_tree_status));
    cmd_append(cmd, temp_sprintf("-DBUILD_TIME=\"%s\"", utc_build_time));
    
    if (compile_only) cmd_append(cmd, "-c");
    cmd_append(cmd, "-o", unit->output_path);
    for (size_t i = 0; i < unit->input_paths_count; ++i) {
      if (!compile_only && sv_end_with(sv_from_cstr(unit->input_paths[i]), ".h")) continue;
      nob_cc_inputs(cmd, unit->input_paths[i]);
    }
    if (!cmd_run(cmd)) nob_return_defer(false);
  }
  nob_log(NOB_INFO, "Unit '%s' is up to date", unit->output_path);

defer:
  memset(unit, 0, sizeof(*unit));
  temp_rewind(save_point);
  return true;
}


bool install_mori(Cmd *cmd, const char *output_path, const char *install_location);
int main(int argc, char **argv) {
  NOB_GO_REBUILD_URSELF(argc, argv);

  const char *program_name = shift(argv, argc);
  const char *install_location = NULL;
  bool run_requested = false;
  bool use_debug = false;
  bool optimize = false;

  while (argc > 0) {
    const char *arg = shift(argv, argc);

    if (streq(arg, "-B")) {
      build_demanded = true;
      continue;
    }

    if (streq(arg, "-g")) {
      use_debug = true;
      continue;
    }

    if (streq(arg, "-O")) {
      optimize = true;
      continue;
    }

    if (streq(arg, "run")) {
      run_requested = true;
      break;
    }

    if (streq(arg, "install")) {
      optimize = true;

      if (argc == 0) {
        nob_log(ERROR, "Missing to pass install location");
        usage(program_name);
        return 1;
      }
      install_location = shift(argv, argc);
      break;
    }

    if (streq(arg, "help")) {
      usage(program_name);
      return 0;
    }
    
    nob_log(ERROR, "Unknown argument provided to build system: %s", arg);
    usage(program_name);
    return 1;
  }

  Cmd cmd = {0};
  if (!mkdir_if_not_exists(BUILD_FOLDER)) return 1;
  Comp_Unit unit = {0};

  const char *mori_output = BUILD_FOLDER"/mori";
  if (optimize)  mori_output = temp_sprintf("%s.optimized", mori_output);
  if (use_debug) mori_output = temp_sprintf("%s.debug", mori_output);
  if (!optimize && !use_debug) mori_output = BUILD_FOLDER"/mori";

  unit.output_path = mori_output;
  comp_unit_add_input(&unit, "./main.c");
  comp_unit_add_input(&unit, "./ext_sv.h");
  comp_unit_add_input(&unit, "./ansi_term.h");
  unit.flags = COMP_UNIT_FLAG_FSANITIZE;
  if (use_debug) unit.flags |= COMP_UNIT_FLAG_DEBUG_INFO;
  if (optimize)  unit.flags |= COMP_UNIT_FLAG_OPTIMIZE;
  if (!build_if_needed(&cmd, &unit)) return 1;

  if (run_requested) {
    cmd_append(&cmd, mori_output);
    for (size_t i = 0; i < argc; ++i) cmd_append(&cmd, argv[i]);
    if (!cmd_run(&cmd)) return 1;
  }

  if (install_location) {
    if (!install_mori(&cmd, mori_output, install_location)) return 1;
  }

  return 0;
}

bool install_mori(Cmd *cmd, const char *output_path, const char *install_location) {
  const char *full_path = realpath(install_location, NULL);
  if (!full_path) {
    nob_log(WARNING, "realpath(3): %s", strerror(errno));
    full_path = install_location; // No real path? Well fuk it, we ball
  }

  const char *dir;
  const char *fname;
  if (file_exists(full_path)) {
    File_Type full_path_type = get_file_type(full_path);
    if (full_path_type == FILE_DIRECTORY) {
      String_View full_path_sv = sv_from_cstr(full_path);
      while (sv_ends_with_cstr(full_path_sv, "/")) {
        sv_chop_right(&full_path_sv, 1);
      }
      full_path = temp_sprintf(SV_Fmt"/mori", SV_Arg(full_path_sv));
    } else if (full_path_type == FILE_SYMLINK) {
      nob_log(ERROR, "Item `%s` is a symlink so can't install build in it", dir);
      return false;
    } else if (full_path_type != FILE_REGULAR) {
      nob_log(ERROR, "Item `%s` is a mystery file type so can't install build in it", dir);
      return false;
    }
  }

  dir = temp_dir_name(full_path);
  fname = temp_file_name(full_path);
  if (!file_exists(dir)) {
    nob_log(ERROR, "Folder `%s` does not exist so can't install build in it with name `%s`", dir, fname);
    return false;
  }
  if (get_file_type(dir) != FILE_DIRECTORY) {
    nob_log(ERROR, "Item `%s` is not a directory so can't install build in it with name `%s`", dir, fname);
    return false;
  }

  if (!copy_file(output_path, full_path)) {
    nob_log(ERROR, "Install failed!");
    return false;
  }

  nob_log(INFO, "Install done!");
  return true;
}


const char *get_git_tree_status(Cmd *cmd, String_Builder *sb) {
  const char *result = "unknown";
  size_t init_sb_count = sb->count;
  Log_Level lvl = minimal_log_level;
  minimal_log_level = WARNING;
  cmd_append(cmd, "git", "status", "--porcelain");
  if (cmd_run(cmd, .stdout_sb = sb)) {
    String_View sv = sv_from_parts(sb->items + init_sb_count, sb->count - init_sb_count);
    sv = sv_trim(sv);
    return_defer(sv.count > 0 ? "dirty" : "clean");
  }
defer:
  minimal_log_level = lvl;
  sb->count = init_sb_count;
  return result;
}

const char *get_git_commit_hash(Cmd *cmd, String_Builder *sb) {
  size_t init_sb_count = sb->count;
  const char *result;
  Log_Level lvl = minimal_log_level;
  minimal_log_level = WARNING;
  cmd_append(cmd, "git", "rev-parse", "HEAD");
  if (cmd_run(cmd, .stdout_sb = sb)) {
    String_View sv = sv_from_parts(sb->items + init_sb_count, sb->count - init_sb_count);
    sv = sv_trim(sv);
    if (sv.count > 0) {
      const char *commit_hash = temp_sprintf(SV_Fmt, SV_Arg(sv));
      return_defer(commit_hash);
    }
  }
  result = "unknown";
defer:
  minimal_log_level = lvl;
  sb->count = init_sb_count;
  return result;
}

const char *get_git_branch(Cmd *cmd, String_Builder *sb) {
  size_t init_sb_count = sb->count;
  const char *result;
  Log_Level lvl = minimal_log_level;
  minimal_log_level = WARNING;
  cmd_append(cmd, "git", "rev-parse", "--abbrev-ref", "HEAD");
  if (cmd_run(cmd, .stdout_sb = sb)) {
    String_View sv = sv_from_parts(sb->items + init_sb_count, sb->count - init_sb_count);
    sv = sv_trim(sv);
    if (sv.count > 0) {
      const char *git_branch = temp_sprintf(SV_Fmt, SV_Arg(sv));
      return_defer(git_branch);
    }
  }
  result = "unknown";
defer:
  minimal_log_level = lvl;
  sb->count = init_sb_count;
  return result;
}

const char *get_time_utc(void) {
  time_t now = time(NULL);
  if (now == (time_t)-1) return "unknown";
  struct tm *tm = gmtime(&now);
  if (tm == NULL) return "unknown";
  // Arbitrarily picked 2^6 for no other reason than it looks nice in me head
  const size_t cap = 64;
  char *str = temp_alloc(cap);
  strftime(str, cap, "%d/%m/%Y %H:%M:%S UTC", tm);
  return str;
}
