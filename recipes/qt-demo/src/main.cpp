// qt-demo: a small Qt Widgets app for Wasm Linux. A label, a button, a text
// field, a slider and an animated, custom-painted area. Everything it sees
// (window size, clicks, keys, frames painted) goes to stdout, one line each,
// so a test can follow along.
#include <QApplication>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <QWindow>
#include <QtMath>
#include <cstdio>

static void say(const QString &s)
{
	std::printf("qt-demo: %s\n", s.toUtf8().constData());
	std::fflush(stdout);
}

// A painted area: a gradient sky and a ball that circles around.
class Orbit : public QWidget
{
public:
	explicit Orbit(QWidget *parent = nullptr) : QWidget(parent)
	{
		setMinimumSize(200, 140);
		connect(&timer, &QTimer::timeout, this, [this] { angle += 0.08; update(); });
		timer.start(40);
	}
	int frames = 0;

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		QLinearGradient sky(0, 0, 0, height());
		sky.setColorAt(0, QColor(0x1e, 0x3c, 0x72));
		sky.setColorAt(1, QColor(0x2a, 0x7a, 0xe2));
		p.fillRect(rect(), sky);
		const QPointF c(width() / 2.0, height() / 2.0);
		const qreal r = qMin(width(), height()) * 0.32;
		p.setPen(QPen(QColor(255, 255, 255, 90), 2));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(c, r, r);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0xff, 0xc1, 0x07));
		p.drawEllipse(c + QPointF(r * qCos(angle), r * qSin(angle)), 14, 14);
		p.setPen(Qt::white);
		p.drawText(rect().adjusted(8, 6, -8, -6), Qt::AlignLeft | Qt::AlignTop,
			   QStringLiteral("frame %1").arg(frames));
		if (++frames % 25 == 1)
			say(QStringLiteral("frame %1 painted (%2x%3)").arg(frames).arg(width()).arg(height()));
	}

private:
	QTimer timer;
	qreal angle = 0;
};

// Reports input that reaches any widget of the app.
class InputLog : public QObject
{
protected:
	bool eventFilter(QObject *o, QEvent *e) override
	{
		if (e->type() == QEvent::MouseButtonPress && o->isWidgetType()) {
			auto *m = static_cast<QMouseEvent *>(e);
			say(QStringLiteral("mouse press on %1 at %2,%3")
				.arg(QString::fromLatin1(o->metaObject()->className()))
				.arg(m->position().x()).arg(m->position().y()));
		} else if (e->type() == QEvent::KeyPress && o->isWidgetType()) {
			auto *k = static_cast<QKeyEvent *>(e);
			say(QStringLiteral("key press %1 text '%2' on %3").arg(k->key()).arg(k->text())
				.arg(QString::fromLatin1(o->metaObject()->className())));
		}
		return false;
	}
};

class Main : public QWidget
{
public:
	Main()
	{
		setWindowTitle(QStringLiteral("Qt on Wasm Linux"));
		auto *title = new QLabel(QStringLiteral("<b>Hello from Qt %1</b> - native Wasm, no emulation")
					 .arg(QString::fromLatin1(qVersion())));
		button = new QPushButton(QStringLiteral("Click me"));
		auto *count = new QLabel(QStringLiteral("clicked 0 times"));
		edit = new QLineEdit;
		edit->setPlaceholderText(QStringLiteral("type here"));
		auto *slider = new QSlider(Qt::Horizontal);
		orbit = new Orbit;

		auto *row = new QHBoxLayout;
		row->addWidget(button);
		row->addWidget(count, 1);
		auto *layout = new QVBoxLayout(this);
		layout->addWidget(title);
		layout->addLayout(row);
		layout->addWidget(edit);
		layout->addWidget(slider);
		layout->addWidget(orbit, 1);

		connect(button, &QPushButton::clicked, this, [this, count] {
			++clicks;
			count->setText(QStringLiteral("clicked %1 time%2").arg(clicks).arg(clicks == 1 ? "" : "s"));
			say(QStringLiteral("button clicked %1").arg(clicks));
		});
		connect(edit, &QLineEdit::textChanged, this,
			[](const QString &t) { say(QStringLiteral("text is now '%1'").arg(t)); });
		connect(slider, &QSlider::valueChanged, this,
			[](int v) { say(QStringLiteral("slider %1").arg(v)); });
		resize(560, 400);
		edit->setFocus();
		reportTimer.setSingleShot(true);
		connect(&reportTimer, &QTimer::timeout, this, &Main::report);
	}

protected:
	// Where the button is, from the top left of the window's surface
	// (including the title bar Qt draws): enough for a test to click it.
	// Reported half a second after the window is shown and again after it's
	// resized (a compositor can maximize it or add a title bar later).
	void showEvent(QShowEvent *) override { reportTimer.start(500); }
	void resizeEvent(QResizeEvent *) override
	{
		if (isVisible())
			reportTimer.start(500);
	}
	void report()
	{
		const QMargins m = windowHandle() ? windowHandle()->frameMargins() : QMargins();
		const QPoint b = button->mapTo(this, QPoint(button->width() / 2, button->height() / 2));
		say(QStringLiteral("window shown %1x%2, frame margins %3,%4, button center %5,%6")
			.arg(width()).arg(height()).arg(m.left()).arg(m.top())
			.arg(m.left() + b.x()).arg(m.top() + b.y()));
	}

private:
	QPushButton *button;
	QLineEdit *edit;
	Orbit *orbit;
	int clicks = 0;
	QTimer reportTimer;
};

int main(int argc, char **argv)
{
	QApplication app(argc, argv);
	say(QStringLiteral("Qt %1, platform %2").arg(QString::fromLatin1(qVersion()), QGuiApplication::platformName()));
	const QStringList families = QFontDatabase::families();
	say(QStringLiteral("%1 font families: %2").arg(families.size()).arg(families.join(QStringLiteral(", "))));
	InputLog log;
	app.installEventFilter(&log);
	Main w;
	w.show();
	return app.exec();
}
