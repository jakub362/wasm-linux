// cxxtest: checks that C++ works on Wasm Linux (libc++, Wasm exception handling).
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <typeinfo>
#include <vector>

static int failures;
static void check(bool ok, const std::string &what)
{
	std::cout << (ok ? "PASS " : "FAIL ") << what << "\n";
	if (!ok)
		failures++;
}

// Static constructor with an allocation: must run after libc is set up.
static std::string global_greeting = std::string("hello from a static ") + "constructor";

struct Shape {
	virtual ~Shape() = default;
	virtual double area() const = 0;
};
struct Square : Shape {
	double s;
	explicit Square(double v) : s(v) {}
	double area() const override { return s * s; }
};

struct Tracker {
	static int alive;
	Tracker() { alive++; }
	~Tracker() { alive--; }
};
int Tracker::alive = 0;

static void thrower(int depth)
{
	Tracker t;
	if (depth == 0)
		throw std::runtime_error("deep error");
	thrower(depth - 1);
}

int main()
{
	check(global_greeting == "hello from a static constructor", "static constructor: \"" + global_greeting + "\"");

	std::vector<int> v{5, 3, 9, 1};
	std::sort(v.begin(), v.end());
	std::map<std::string, int> m{{"b", 2}, {"a", 1}};
	std::ostringstream os;
	for (int x : v)
		os << x << ",";
	check(os.str() == "1,3,5,9," && m.begin()->first == "a", "containers, sort, stringstream");

	// Exceptions: throw through frames (destructors run), catch by base class.
	try {
		thrower(5);
		check(false, "exception was not thrown");
	} catch (const std::exception &e) {
		check(std::string(e.what()) == "deep error" && Tracker::alive == 0,
		      "exception through 6 frames, destructors ran (" + std::string(e.what()) + ")");
	}
	// Rethrow, nested catch, catch(...), exception_ptr.
	std::exception_ptr ep;
	try {
		try {
			throw 42;
		} catch (int) {
			throw;
		}
	} catch (...) {
		ep = std::current_exception();
	}
	try {
		std::rethrow_exception(ep);
	} catch (int x) {
		check(x == 42, "rethrow + exception_ptr");
	}
	try {
		std::vector<int> small(2);
		(void)small.at(10);
		check(false, "std::out_of_range not thrown");
	} catch (const std::out_of_range &) {
		check(true, "library exception (vector::at -> std::out_of_range)");
	}

	// RTTI + virtual calls.
	std::unique_ptr<Shape> s = std::make_unique<Square>(3);
	check(dynamic_cast<Square *>(s.get()) && s->area() == 9.0 &&
		      std::string(typeid(*s).name()).find("Square") != std::string::npos,
	      "virtual call, dynamic_cast, typeid");

	// Threads, mutex, condition variable, atomics.
	std::atomic<int> counter{0};
	std::mutex mu;
	std::condition_variable cv;
	int ready = 0;
	std::vector<std::thread> threads;
	for (int i = 0; i < 4; i++)
		threads.emplace_back([&] {
			for (int j = 0; j < 10000; j++)
				counter++;
			std::lock_guard<std::mutex> lock(mu);
			ready++;
			cv.notify_one();
		});
	{
		std::unique_lock<std::mutex> lock(mu);
		cv.wait(lock, [&] { return ready == 4; });
	}
	for (auto &t : threads)
		t.join();
	check(counter == 40000, "std::thread x4, mutex, condition_variable, atomic");

	// An exception thrown and caught inside a thread.
	std::string thread_msg;
	std::thread([&] {
		try {
			throw std::logic_error("thread error");
		} catch (const std::exception &e) {
			thread_msg = e.what();
		}
	}).join();
	check(thread_msg == "thread error", "exception inside a thread");

	// Files and std::filesystem.
	namespace fs = std::filesystem;
	fs::create_directories("/tmp/cxxtest/dir");
	std::ofstream("/tmp/cxxtest/dir/file.txt") << "fs works\n";
	std::string line;
	std::getline(std::ifstream("/tmp/cxxtest/dir/file.txt"), line);
	int entries = 0;
	for (auto &e : fs::recursive_directory_iterator("/tmp/cxxtest"))
		(void)e, entries++;
	check(line == "fs works" && entries == 2, "fstream + std::filesystem");
	fs::remove_all("/tmp/cxxtest");

	auto t0 = std::chrono::steady_clock::now();
	std::this_thread::sleep_for(std::chrono::milliseconds(20));
	auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
	std::function<int(int)> twice = [](int x) { return x * 2; };
	check(ms >= 19 && twice(21) == 42, "chrono + sleep_for + std::function");

	std::cout << "cxxtest: " << (failures ? std::to_string(failures) + " FAILED" : std::string("all passed")) << std::endl;
	return failures != 0;
}
