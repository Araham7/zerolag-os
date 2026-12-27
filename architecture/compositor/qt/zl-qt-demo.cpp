// zl-qt-demo: Qt 6 Widgets ki Settings screen, qzldisplay plugin se ZeroLag compositor pe.
// zl-ui-demo aur zl-lvgl jaisi hi screen, taaki wahi nakli-ungli test (send-input.py ui) chale.
#include <QApplication>
#include <QCheckBox>
#include <QLabel>
#include <QProxyStyle>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <cstdio>

// Slider pe jahan ungli lage wahin value (phone jaisa), page-step nahi.
class TouchStyle : public QProxyStyle {
public:
	using QProxyStyle::QProxyStyle;
	int styleHint(StyleHint h, const QStyleOption *o, const QWidget *w, QStyleHintReturn *r) const override
	{
		if (h == SH_Slider_AbsoluteSetButtons) return Qt::LeftButton;
		return QProxyStyle::styleHint(h, o, w, r);
	}
};

static void print_widget(int idx, const char *kind, const char *name, int x, int y, int w, int h)
{
	std::printf("zl-ui: widget %d %s \"%s\" at %d %d %d %d\n", idx, kind, name, x, y, w, h);
}

int main(int argc, char **argv)
{
	QApplication app(argc, argv);
	app.setStyle(new TouchStyle("Fusion"));
	QFont f = app.font(); f.setPointSize(13); app.setFont(f);

	QWidget win;
	win.setFixedSize(480, 720);
	auto *lay = new QVBoxLayout(&win);
	lay->setContentsMargins(24, 24, 24, 24);
	lay->setSpacing(18);
	auto *title = new QLabel("ZeroLag OS  (Qt 6)");
	QFont tf = title->font(); tf.setPointSize(20); tf.setBold(true); title->setFont(tf);
	auto *blabel = new QLabel("Brightness  50%");
	auto *slider = new QSlider(Qt::Horizontal);
	slider->setRange(0, 100); slider->setValue(50); slider->setMinimumHeight(40);
	auto *wifi = new QCheckBox("Wi-Fi");
	auto *btn = new QPushButton("Tap me");
	btn->setMinimumHeight(56);
	auto *count = new QLabel("Taps: 0");
	for (QWidget *w : { (QWidget *)title, (QWidget *)blabel, (QWidget *)slider, (QWidget *)wifi, (QWidget *)btn, (QWidget *)count })
		lay->addWidget(w);
	lay->addStretch();

	int taps = 0;
	QObject::connect(slider, &QSlider::valueChanged, [&](int v) { blabel->setText(QString("Brightness  %1%").arg(v)); });
	QObject::connect(wifi, &QCheckBox::toggled, [&](bool on) { std::printf("zl-qt: wifi %s\n", on ? "on" : "off"); std::fflush(stdout); });
	QObject::connect(btn, &QPushButton::clicked, [&] {
		count->setText(QString("Taps: %1").arg(++taps));
		std::printf("zl-qt: taps %d\n", taps); std::fflush(stdout);
	});
	win.show();

	// Widgets ki screen pe jagah, send-input.py "ui" format mein (slider: track x+14..x+w-14 aur y+40).
	QTimer::singleShot(300, [&] {
		QPoint s = slider->mapToGlobal(QPoint(0, 0));
		print_widget(1, "slider", "Brightness", s.x() - 14 + 8, s.y() + slider->height() / 2 - 40, slider->width() + 28 - 16, 58);
		QPoint c = wifi->mapToGlobal(QPoint(0, 0));
		print_widget(2, "toggle", "Wi-Fi", c.x() + 10 + 30 - 60, c.y(), 60, wifi->height());
		QPoint b = btn->mapToGlobal(QPoint(0, 0));
		print_widget(3, "button", "Tap me", b.x(), b.y(), btn->width(), btn->height());
		std::printf("zl-qt: widgets taiyaar\n"); std::fflush(stdout);
	});
	int rc = app.exec();
	std::printf("zl-qt: final taps %d, brightness %d%%, wifi %s\n", taps, slider->value(), wifi->isChecked() ? "on" : "off");
	return rc;
}
