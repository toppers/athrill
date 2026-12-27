#include "process_copy.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace {
void check(bool ok, const std::string &message)
{
	if (!ok) {
		fprintf(stderr, "FAIL %s\n", message.c_str());
		_exit(1);
	}
}

void refusals(const ProcessCopy &process)
{
	int ends[2];
	check(pipe(ends) == 0 && process.refusal(1).find("pipe") != std::string::npos, "pipe");
	close(ends[0]);
	close(ends[1]);
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, ends) == 0) {
		check(process.refusal(1).find("socket") != std::string::npos, "socket");
		close(ends[0]);
		close(ends[1]);
	}
	else {
		perror("socketpair skipped");
	}
	std::atomic<bool> stop{false};
	std::thread thread([&] {
		while (!stop) {
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	});
	check(process.refusal(1).find("thread") != std::string::npos, "thread");
	stop = true;
	thread.join();
	void *memory = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
	check(memory != MAP_FAILED && process.refusal(1).find("mapping") != std::string::npos, "shared memory");
	munmap(memory, 4096);
}

char read_byte(int fd)
{
	char byte;
	check(read(fd, &byte, 1) == 1, "read");
	return byte;
}

void files(const ProcessCopy &process)
{
	int disk = open("disk", O_CREAT | O_RDWR, 0600);
	check(disk >= 0 && write(disk, "abc", 3) == 3 && lseek(disk, 1, SEEK_SET) == 1, "disk");
	int append = open("disk", O_WRONLY | O_APPEND | O_CLOEXEC);
	int reader = open("disk", O_RDONLY);
	int gone = open("gone", O_CREAT | O_RDWR, 0600);
	check(gone >= 0 && write(gone, "old", 3) == 3, "gone");
	int old = open("gone", O_RDONLY);
	check(unlink("gone") == 0 && close(gone) == 0, "unlink");
	int input = open("input", O_WRONLY | O_CREAT, 0600);
	check(input >= 0 && write(input, "xy", 2) == 2 && close(input) == 0, "input");
	input = open("input", O_RDONLY);
	int moved = open("moved", O_CREAT | O_RDWR, 0600);
	check(moved >= 0 && write(moved, "A", 1) == 1 && close(moved) == 0, "original");
	moved = open("moved", O_RDONLY);
	check(unlink("moved") == 0, "replace");
	int other = open("moved", O_CREAT | O_RDWR, 0600);
	check(other >= 0 && write(other, "B", 1) == 1 && close(other) == 0, "replacement");
	auto reason = process.refusal(1);
	check(reason.empty(), reason);
	pid_t pid = fork();
	check(pid >= 0, "fork");
	if (pid == 0) {
		reason = process.own_files();
		check(reason.empty(), reason);
		check(read_byte(moved) == 'A', "replaced path");
		check(read_byte(input) == 'x' && read_byte(old) == 'o', "read-only files");
		check(write(disk, "B", 1) == 1 && write(append, "d", 1) == 1, "write");
		check(read_byte(reader) == 'a' && read_byte(reader) == 'B' && read_byte(reader) == 'c'
			&& read_byte(reader) == 'd', "one private file with separate positions");
		check((fcntl(append, F_GETFL) & O_APPEND) && (fcntl(append, F_GETFD) & FD_CLOEXEC)
			&& (fcntl(reader, F_GETFL) & O_ACCMODE) == O_RDONLY, "flags");
		_exit(0);
	}
	int status;
	check(waitpid(pid, &status, 0) == pid && status == 0, "child");
	check(read_byte(input) == 'x' && read_byte(old) == 'o' && read_byte(disk) == 'b'
		&& read_byte(reader) == 'a' && lseek(disk, 0, SEEK_END) == 3, "parent untouched");
	check(read_byte(moved) == 'A', "original position");
	for (int fd : {disk, append, reader, old, input, moved}) {
		close(fd);
	}
	unlink("disk");
	unlink("input");
	unlink("moved");
}
}

int main()
{
	int inherited[2];
	check(pipe(inherited) == 0, "inherited pipe");
	ProcessCopy process;
	auto reason = process.refusal(1);
	check(reason.empty(), reason);
	refusals(process);
	char dir[] = "private-XXXXXX";
	check(mkdtemp(dir) != nullptr && chdir(dir) == 0 && setenv("TMPDIR", ".", 1) == 0, "directory");
	files(process);
	check(std::filesystem::is_empty(".") && chdir("..") == 0 && rmdir(dir) == 0, "no files left");
	puts("PASS private files and refusals");
}
