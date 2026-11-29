// qtcoretest: Qt Core across threads on Wasm Linux. QMutex under contention,
// QWaitCondition ping-pong, queued signals and posted events between threads.
// One line per check, "qtcoretest: all passed" at the end.
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QMutex>
#include <QThread>
#include <QTimer>
#include <QWaitCondition>
#include <atomic>
#include <cstdio>

static int failed;
static void report(bool ok, const char *what, qint64 ms)
{
	std::printf("%s %s (%lld ms)\n", ok ? "PASS" : "FAIL", what, (long long)ms);
	std::fflush(stdout);
	if (!ok)
		failed++;
}

class Receiver : public QObject
{
public:
	int got = 0;
	bool event(QEvent *e) override
	{
		if (e->type() == QEvent::User) {
			got++;
			return true;
		}
		return QObject::event(e);
	}
};

int main(int argc, char **argv)
{
	QCoreApplication app(argc, argv);
	QElapsedTimer t;

	{
		t.start();
		QMutex m;
		long counter = 0;
		auto work = [&] { for (int i = 0; i < 20000; i++) { QMutexLocker l(&m); counter++; } };
		QThread *a = QThread::create(work), *b = QThread::create(work);
		a->start(); b->start();
		work();
		a->wait(); b->wait();
		delete a; delete b;
		report(counter == 60000, "QMutex, 3 threads x 20000 locks", t.elapsed());
	}
	{
		t.start();
		QMutex m;
		QWaitCondition cond;
		int turn = 0;
		const int rounds = 500;
		QThread *other = QThread::create([&] {
			for (int i = 0; i < rounds; i++) {
				QMutexLocker l(&m);
				while (turn != 1) cond.wait(&m);
				turn = 0;
				cond.wakeAll();
			}
		});
		other->start();
		for (int i = 0; i < rounds; i++) {
			QMutexLocker l(&m);
			turn = 1;
			cond.wakeAll();
			while (turn != 0) cond.wait(&m);
		}
		other->wait();
		delete other;
		report(true, "QWaitCondition ping-pong, 500 rounds", t.elapsed());
	}
	{
		t.start();
		Receiver r;
		const int n = 2000;
		QThread *poster = QThread::create([&] {
			for (int i = 0; i < n; i++)
				QCoreApplication::postEvent(&r, new QEvent(QEvent::User));
		});
		poster->start();
		QTimer::singleShot(30000, &app, &QCoreApplication::quit);
		QTimer poll;
		QObject::connect(&poll, &QTimer::timeout, &app, [&] { if (r.got == n) app.quit(); });
		poll.start(5);
		// Post to ourselves at the same time, from the main thread.
		for (int i = 0; i < n; i++)
			QCoreApplication::postEvent(&r, new QEvent(QEvent::User));
		app.exec();
		poster->wait();
		delete poster;
		QCoreApplication::sendPostedEvents(&r);
		report(r.got == 2 * n, "posted events from 2 threads at once", t.elapsed());
	}
	{
		t.start();
		QThread worker;
		QObject target;
		target.moveToThread(&worker);
		std::atomic<int> calls{0};
		worker.start();
		for (int i = 0; i < 300; i++)
			QMetaObject::invokeMethod(&target, [&] { calls++; }, Qt::QueuedConnection);
		QMetaObject::invokeMethod(&target, [&] { QThread::currentThread()->quit(); }, Qt::QueuedConnection);
		const bool done = worker.wait(30000);
		report(done && calls == 300, "queued calls into a QThread event loop", t.elapsed());
	}
	std::printf(failed ? "qtcoretest: %d failed\n" : "qtcoretest: all passed\n", failed);
	return failed ? 1 : 0;
}
