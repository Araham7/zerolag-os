// qzldisplay: Qt 6 ka QPA platform plugin jo seedha zl-display (ZeroLag OS compositor) se baat karta hai.
// Qt (The Qt Company, LGPL-3.0/GPL) yahan copy nahi hai; ye plugin Qt ke public QPA interface pe bana hai.
//
// Kaam: ek top-level window = ek zl-display surface. Qt raster engine se QImage mein banata hai,
// flush pe sirf badla hissa zl-display ke khaali buffer mein copy aur commit. zl-display ka touch
// Qt ko mouse press/move/release ki tarah jaata hai (widgets ke liye). Chalana: -platform zldisplay
#include <qpa/qplatformintegrationplugin.h>
#include <qpa/qplatformintegration.h>
#include <qpa/qplatformscreen.h>
#include <qpa/qplatformwindow.h>
#include <qpa/qplatformbackingstore.h>
#include <qpa/qwindowsysteminterface.h>
#include <QtGui/private/qgenericunixeventdispatcher_p.h>
#include <QtGui/private/qfreetypefontdatabase_p.h>
#include <QCoreApplication>
#include <QImage>
#include <QSocketNotifier>
#include <QWindow>
#include <poll.h>
#include <cstdio>
#include <cstring>

extern "C" {
#include "zl/display.h"
}

class ZlIntegration;
static ZlIntegration *g_zl;

class ZlScreen : public QPlatformScreen {
public:
	QRect geom;
	QRect geometry() const override { return geom; }
	int depth() const override { return 32; }
	QImage::Format format() const override { return QImage::Format_RGB32; }
	QSizeF physicalSize() const override { return QSizeF(geom.width() / 6.0, geom.height() / 6.0); }  // ~150 dpi
};

class ZlWindow : public QPlatformWindow {
public:
	explicit ZlWindow(QWindow *w);
	void setVisible(bool v) override;
	void setGeometry(const QRect &r) override;
	WId winId() const override { return WId(1); }
};

class ZlIntegration : public QPlatformIntegration {
public:
	struct zl_display d {};
	struct zl_surface s {};
	bool have_surface = false;
	ZlScreen *screen = nullptr;
	QWindow *window = nullptr;          // v0: ek hi window
	int down = 0;
	quint64 pend_ts = 0;                 // agla commit is touch ka jawab
	struct { int x0, y0, x1, y1; } stale[2] = {};
	QFreeTypeFontDatabase fonts;
	QSocketNotifier *notifier = nullptr;

	ZlIntegration()
	{
		g_zl = this;
		if (zl_display_connect(&d, nullptr)) qFatal("qzldisplay: zl-compositor se nahi juda (ZL_DISPLAY_SOCKET?)");
		screen = new ZlScreen;
		screen->geom = QRect(0, 0, int(d.screen_w), int(d.screen_h));
	}
	~ZlIntegration() override { zl_display_close(&d, have_surface ? &s : nullptr); }

	void initialize() override
	{
		QWindowSystemInterface::handleScreenAdded(screen);
		notifier = new QSocketNotifier(d.fd, QSocketNotifier::Read);
		QObject::connect(notifier, &QSocketNotifier::activated, [this] { dispatch(); });
	}
	bool hasCapability(Capability c) const override { return c == ThreadedPixmaps; }
	QPlatformWindow *createPlatformWindow(QWindow *w) const override { return new ZlWindow(w); }
	QPlatformBackingStore *createPlatformBackingStore(QWindow *w) const override;
	QPlatformFontDatabase *fontDatabase() const override { return const_cast<QFreeTypeFontDatabase *>(&fonts); }
	QAbstractEventDispatcher *createEventDispatcher() const override { return createUnixEventDispatcher(); }

	static void on_input(void *ctx, int x, int y, int dn, uint64_t ts)
	{
		auto *z = static_cast<ZlIntegration *>(ctx);
		if (!z->window) return;
		QPointF local(x, y), global(x + z->s.x, y + z->s.y);
		QEvent::Type type = dn && !z->down ? QEvent::MouseButtonPress : !dn && z->down ? QEvent::MouseButtonRelease : QEvent::MouseMove;
		Qt::MouseButtons state = dn ? Qt::LeftButton : Qt::NoButton;
		Qt::MouseButton button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
		QWindowSystemInterface::handleMouseEvent(z->window, local, global, state, button, type);
		z->down = dn;
		if (!z->pend_ts) z->pend_ts = ts;
	}

	void dispatch()
	{
		struct zl_display_events ev = {};
		ev.input = on_input; ev.ctx = this;
		if (zl_display_dispatch(&d, have_surface ? &s : nullptr, &ev) < 0) {
			std::printf("qzldisplay: compositor band, app band\n"); std::fflush(stdout);
			notifier->setEnabled(false);
			QCoreApplication::quit();
		}
	}

	// flush: image ka badla hissa (aur doosre buffer ka purana hissa) khaali buffer mein, phir commit
	void flush(QWindow *w, const QImage &img, const QRect &r)
	{
		if (!have_surface) {
			QRect g = w->handle()->geometry();
			if (zl_surface_create(&d, &s, g.x(), g.y(), uint32_t(img.width()), uint32_t(img.height()))) {
				std::fprintf(stderr, "qzldisplay: surface nahi bani\n"); return;
			}
			have_surface = true; window = w;
			for (auto &b : stale) b = { 0, 0, img.width(), img.height() };
		}
		for (auto &b : stale) {
			if (b.x1 <= b.x0) { b = { r.left(), r.top(), r.right() + 1, r.bottom() + 1 }; continue; }
			b.x0 = qMin(b.x0, r.left()); b.y0 = qMin(b.y0, r.top());
			b.x1 = qMax(b.x1, r.right() + 1); b.y1 = qMax(b.y1, r.bottom() + 1);
		}
		int bi; uint32_t *px;
		for (int tries = 0; !(px = zl_surface_buffer(&s, &bi)) && tries < 50; tries++) {   // dono busy: RELEASE ka intezaar
			struct pollfd p = { d.fd, POLLIN, 0 };
			poll(&p, 1, 2);
			dispatch();
		}
		if (!px) return;
		auto &b = stale[bi];
		int x0 = qMax(0, b.x0), y0 = qMax(0, b.y0), x1 = qMin(int(s.w), b.x1), y1 = qMin(int(s.h), b.y1);
		for (int y = y0; y < y1; y++)
			std::memcpy(px + size_t(y) * s.w + x0, img.constScanLine(y) + size_t(x0) * 4, size_t(x1 - x0) * 4);
		b = {};
		zl_surface_commit(&d, &s, bi, x0, y0, uint32_t(x1 - x0), uint32_t(y1 - y0), pend_ts);
		pend_ts = 0;
		static bool first = true;
		if (first) { first = false; std::printf("qzldisplay: pehla frame bheja\n"); std::fflush(stdout); }
	}
};

ZlWindow::ZlWindow(QWindow *w) : QPlatformWindow(w)
{
	QRect g = w->geometry();
	if (g.width() <= 0 || g.height() <= 0) g.setSize(QSize(480, 720));
	QRect sc = g_zl->screen->geom;
	g.moveTopLeft(QPoint((sc.width() - g.width()) / 2, (sc.height() - g.height()) / 2));   // beech mein
	QPlatformWindow::setGeometry(g);
}

void ZlWindow::setGeometry(const QRect &r)
{
	if (g_zl->have_surface) return;      // v0: surface ka size baad mein nahi badalta
	QRect g = r; QRect sc = g_zl->screen->geom;
	g.moveTopLeft(QPoint((sc.width() - g.width()) / 2, (sc.height() - g.height()) / 2));
	QPlatformWindow::setGeometry(g);
	QWindowSystemInterface::handleGeometryChange(window(), g);
}

void ZlWindow::setVisible(bool v)
{
	QPlatformWindow::setVisible(v);
	if (v) QWindowSystemInterface::handleExposeEvent(window(), QRect(QPoint(), geometry().size()));
}

class ZlBackingStore : public QPlatformBackingStore {
public:
	QImage img;
	explicit ZlBackingStore(QWindow *w) : QPlatformBackingStore(w) {}
	QPaintDevice *paintDevice() override { return &img; }
	void resize(const QSize &size, const QRegion &) override
	{
		if (img.size() != size) { img = QImage(size, QImage::Format_RGB32); img.fill(Qt::white); }
	}
	void flush(QWindow *w, const QRegion &region, const QPoint &offset) override
	{
		Q_UNUSED(offset);
		g_zl->flush(w, img, region.boundingRect().intersected(img.rect()));
	}
};

QPlatformBackingStore *ZlIntegration::createPlatformBackingStore(QWindow *w) const { return new ZlBackingStore(w); }

class ZlPlugin : public QPlatformIntegrationPlugin {
	Q_OBJECT
	Q_PLUGIN_METADATA(IID QPlatformIntegrationFactoryInterface_iid FILE "zldisplay.json")
public:
	QPlatformIntegration *create(const QString &key, const QStringList &) override
	{
		return key.compare(QLatin1String("zldisplay"), Qt::CaseInsensitive) == 0 ? new ZlIntegration : nullptr;
	}
};

#include "qzldisplay.moc"
