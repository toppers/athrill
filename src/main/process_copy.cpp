#include "process_copy.h"

#if defined(__APPLE__) || defined(__linux__)
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

#ifdef __APPLE__
#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <sys/clonefile.h>
#else
#include <dirent.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#endif

namespace {
struct File {
	int fd;
	int flags;
	int descriptor_flags;
	off_t position;
	std::string path;
};

using Identity = std::pair<dev_t, ino_t>;
using Groups = std::map<Identity, std::vector<File>>;

Identity identity(const struct stat &st)
{
	return {st.st_dev, st.st_ino};
}

std::string failure(const std::string &what)
{
	return what + ": " + std::strerror(errno);
}

#ifdef __APPLE__
bool descriptors(std::vector<int> &fds)
{
	std::vector<proc_fdinfo> entries(32);
	for (;;) {
		int size = static_cast<int>(entries.size() * sizeof(proc_fdinfo));
		int bytes = proc_pidinfo(getpid(), PROC_PIDLISTFDS, 0, entries.data(), size);
		if (bytes <= 0) {
			return false;
		}
		if (bytes < size) {
			for (size_t i = 0; i < bytes / sizeof(proc_fdinfo); i++) {
				fds.push_back(entries[i].proc_fd);
			}
			return true;
		}
		entries.resize(entries.size() * 2);
	}
}

int threads()
{
	thread_act_array_t list;
	mach_msg_type_number_t count;
	if (task_threads(mach_task_self(), &list, &count) != KERN_SUCCESS) {
		return -1;
	}
	for (mach_msg_type_number_t i = 0; i < count; i++) {
		mach_port_deallocate(mach_task_self(), list[i]);
	}
	vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(list), count * sizeof(*list));
	return static_cast<int>(count);
}

std::string mappings()
{
	mach_vm_address_t address = 0;
	natural_t depth = 0;
	for (;;) {
		mach_vm_size_t size;
		vm_region_submap_info_data_64_t info;
		mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
		auto status = mach_vm_region_recurse(mach_task_self(), &address, &size, &depth,
			reinterpret_cast<vm_region_recurse_info_t>(&info), &count);
		if (status == KERN_INVALID_ADDRESS) {
			return {};
		}
		if (status != KERN_SUCCESS) {
			return "cannot inspect memory mappings";
		}
		if (info.is_submap) {
			depth++;
			continue;
		}
		if (info.inheritance == VM_INHERIT_SHARE && (info.protection & VM_PROT_WRITE)) {
			return "writable shared memory mapping";
		}
		address += size;
	}
}

std::string path_of(int fd)
{
	char path[MAXPATHLEN];
	return fcntl(fd, F_GETPATH, path) == 0 ? path : "";
}
#else
bool directory(const char *path, std::vector<int> &entries)
{
	DIR *dir = opendir(path);
	if (dir == nullptr) {
		return false;
	}
	for (;;) {
		errno = 0;
		auto entry = readdir(dir);
		if (entry == nullptr) {
			break;
		}
		if (entry->d_name[0] != '.') {
			entries.push_back(std::atoi(entry->d_name));
		}
	}
	bool ok = errno == 0;
	entries.erase(std::remove(entries.begin(), entries.end(), dirfd(dir)), entries.end());
	return closedir(dir) == 0 && ok;
}

bool descriptors(std::vector<int> &fds)
{
	return directory("/proc/self/fd", fds);
}

int threads()
{
	std::vector<int> ids;
	return directory("/proc/self/task", ids) ? static_cast<int>(ids.size()) : -1;
}

std::string mappings()
{
	FILE *maps = fopen("/proc/self/maps", "r");
	if (maps == nullptr) {
		return failure("cannot inspect memory mappings");
	}
	std::string reason;
	char line[4096];
	while (fgets(line, sizeof(line), maps)) {
		char flags[5];
		if (sscanf(line, "%*s %4s", flags) == 1 && flags[1] == 'w' && flags[3] == 's') {
			reason = "writable shared memory mapping";
			break;
		}
	}
	if (ferror(maps)) {
		reason = failure("cannot read memory mappings");
	}
	fclose(maps);
	return reason;
}

std::string fd_path(int fd)
{
	return "/proc/self/fd/" + std::to_string(fd);
}

std::string path_of(int fd)
{
	char path[4096];
	ssize_t size = readlink(fd_path(fd).c_str(), path, sizeof(path));
	return size < 0 || static_cast<size_t>(size) == sizeof(path) ? "" : std::string(path, size);
}
#endif

bool special(const struct stat &st)
{
	for (const char *name : {"/dev/null", "/dev/zero", "/dev/urandom"}) {
		struct stat device;
		if (stat(name, &device) == 0 && device.st_rdev == st.st_rdev) {
			return true;
		}
	}
	return false;
}

std::string collect(const std::vector<int> &inherited, Groups &groups)
{
	std::vector<int> fds;
	if (!descriptors(fds)) {
		return failure("cannot list open descriptors");
	}
	for (int fd : fds) {
		if (fd <= 2 || std::find(inherited.begin(), inherited.end(), fd) != inherited.end()) {
			continue;
		}
		std::string name = "descriptor " + std::to_string(fd);
		struct stat st;
		if (fstat(fd, &st) != 0) {
			return failure("cannot inspect " + name);
		}
		if (S_ISCHR(st.st_mode) && special(st)) {
			continue;
		}
		if (!S_ISREG(st.st_mode)) {
			return name + " is a " + (S_ISSOCK(st.st_mode) ? "socket" : S_ISFIFO(st.st_mode) ? "pipe" :
				isatty(fd) ? "terminal" : "non-regular file");
		}
		File file{fd, fcntl(fd, F_GETFL), fcntl(fd, F_GETFD), lseek(fd, 0, SEEK_CUR), path_of(fd)};
		if (file.flags < 0 || file.descriptor_flags < 0 || file.position < 0) {
			return failure("cannot inspect " + name);
		}
		groups[identity(st)].push_back(file);
	}
	return {};
}

bool same_file(int fd, Identity id)
{
	struct stat st;
	return fstat(fd, &st) == 0 && identity(st) == id;
}

bool replace(const File &file, int fd)
{
	return fcntl(fd, F_SETFL, file.flags) == 0 && lseek(fd, file.position, SEEK_SET) == file.position && dup2(fd, file.fd) == file.fd
		&& fcntl(file.fd, F_SETFD, file.descriptor_flags) == 0;
}

bool reopen(const std::vector<File> &files, Identity id)
{
	for (const auto &file : files) {
		int fd = open(file.path.c_str(), O_RDONLY | O_NONBLOCK);
		if (fd < 0) {
			return false;
		}
		bool ok = same_file(fd, id) && replace(file, fd);
		close(fd);
		if (!ok) {
			return false;
		}
	}
	return true;
}

bool copy_range(int source, int target, off_t start, off_t end)
{
	char buffer[65536];
	while (start < end) {
		size_t size = static_cast<size_t>(std::min<off_t>(end - start, sizeof(buffer)));
#ifdef __linux__
		off_t out = start;
		ssize_t copied = copy_file_range(source, &start, target, &out, size, 0);
		if (copied > 0) {
			continue;
		}
#endif
		ssize_t count = pread(source, buffer, size, start);
		if (count <= 0 || pwrite(target, buffer, count, start) != count) {
			return false;
		}
		start += count;
	}
	return true;
}

bool copy_data(int source, int target)
{
	struct stat st;
	if (fstat(source, &st) != 0) {
		return false;
	}
#ifdef __linux__
	if (ioctl(target, FICLONE, source) == 0) {
		return true;
	}
	if (ftruncate(target, st.st_size) != 0) {
		return false;
	}
	for (off_t at = 0; at < st.st_size;) {
		off_t data = lseek(source, at, SEEK_DATA);
		if (data < 0) {
			if (errno == ENXIO) {
				return true;
			}
			return errno == EINVAL && copy_range(source, target, at, st.st_size);
		}
		off_t hole = lseek(source, data, SEEK_HOLE);
		if (hole <= data || !copy_range(source, target, data, hole)) {
			return false;
		}
		at = hole;
	}
	return true;
#else
	return ftruncate(target, st.st_size) == 0 && copy_range(source, target, 0, st.st_size);
#endif
}

std::string folder(const std::string &path)
{
	auto slash = path.rfind('/');
	return slash == path.npos ? "" : path.substr(0, slash + 1);
}

int temporary(const std::string &dir, int source, std::string &name, bool &cloned)
{
#ifdef __linux__
	(void)source;
	(void)cloned;
	int fd = open(dir.c_str(), O_TMPFILE | O_RDWR, 0600);
	if (fd >= 0) {
		name = fd_path(fd);
		return fd;
	}
#endif
	name = dir + "athrill-XXXXXX";
	int temp = mkstemp(name.data());
	if (temp < 0) {
		return -1;
	}
#ifdef __APPLE__
	close(temp);
	if (unlink(name.c_str()) != 0) {
		return -1;
	}
	cloned = fclonefileat(source, AT_FDCWD, name.c_str(), 0) == 0;
	if (!cloned) {
		return open(name.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
	}
	temp = open(name.c_str(), O_RDWR);
	if (temp < 0) {
		if (unlink(name.c_str()) != 0) {
			return -1;
		}
		cloned = false;
		return open(name.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
	}
#endif
	return temp;
}

bool private_file(const std::vector<File> &files, int source)
{
	std::string name;
	bool cloned = false;
	std::string dir = folder(files.front().path);
	int temp = dir.empty() ? -1 : temporary(dir, source, name, cloned);
	if (temp < 0) {
		const char *tmp = getenv("TMPDIR");
		dir = tmp != nullptr && *tmp != '\0' ? tmp : "/tmp";
		temp = temporary(dir + "/", source, name, cloned);
	}
	if (temp < 0) {
		return false;
	}
	std::vector<int> copies;
	for (const auto &file : files) {
		int fd = open(name.c_str(), file.flags & O_ACCMODE);
		if (fd < 0) {
			break;
		}
		copies.push_back(fd);
	}
#ifdef __linux__
	bool ok = name == fd_path(temp) || unlink(name.c_str()) == 0;
#else
	bool ok = unlink(name.c_str()) == 0;
#endif
	ok = ok && copies.size() == files.size() && (cloned || copy_data(source, temp));
	for (size_t i = 0; i < copies.size(); i++) {
		ok = ok && replace(files[i], copies[i]);
		close(copies[i]);
	}
	close(temp);
	return ok;
}

bool isolate(Identity id, const std::vector<File> &files)
{
	bool writable = false;
#ifdef __APPLE__
	int source = -1;
#endif
	for (const auto &file : files) {
		int mode = file.flags & O_ACCMODE;
		writable |= mode != O_RDONLY;
#ifdef __APPLE__
		if (mode != O_WRONLY) {
			source = file.fd;
		}
#endif
	}
	if (!writable && reopen(files, id)) {
		return true;
	}
#ifdef __linux__
	// SEEK_DATA and SEEK_HOLE move the file position. Use a new description even for an unlinked file.
	int fd = open(fd_path(files.front().fd).c_str(), O_RDONLY);
	if (fd < 0) {
		return false;
	}
	bool ok = private_file(files, fd);
	close(fd);
	return ok;
#else
	if (source >= 0) {
		return private_file(files, source);
	}
	for (const auto &file : files) {
		int fd = open(file.path.c_str(), O_RDONLY | O_NONBLOCK);
		if (fd >= 0) {
			bool ok = same_file(fd, id) && private_file(files, fd);
			close(fd);
			if (ok) {
				return true;
			}
		}
	}
	return false;
#endif
}
}

ProcessCopy::ProcessCopy()
{
	if (!descriptors(inherited)) {
		error = failure("cannot list initial descriptors");
	}
}

std::string ProcessCopy::refusal(size_t expected) const
{
	if (!error.empty()) {
		return error;
	}
	auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
	for (;;) {
		int count = threads();
		if (count < 0 || static_cast<size_t>(count) < expected) {
			return "cannot count the process threads";
		}
		if (static_cast<size_t>(count) == expected) {
			break;
		}
		if (std::chrono::steady_clock::now() >= deadline) {
			return "another thread is running";
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	Groups groups;
	auto reason = collect(inherited, groups);
	return reason.empty() ? mappings() : reason;
}

std::string ProcessCopy::own_files() const
{
	Groups groups;
	auto reason = collect(inherited, groups);
	if (!reason.empty()) {
		return reason;
	}
	for (const auto &group : groups) {
		if (!isolate(group.first, group.second)) {
			return "cannot make a private copy of descriptor " + std::to_string(group.second.front().fd);
		}
	}
	return {};
}
#else
ProcessCopy::ProcessCopy() = default;

std::string ProcessCopy::refusal(size_t) const
{
	return "process copying is not available on this system";
}

std::string ProcessCopy::own_files() const
{
	return refusal(0);
}
#endif
