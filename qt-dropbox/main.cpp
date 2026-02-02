#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QByteArray>
#include <QCommandLineParser>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QComboBox>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QMenu>
#include <QMimeData>
#include <QMimeDatabase>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QHttpMultiPart>
#include <QBuffer>
#include <QCryptographicHash>
#include <QClipboard>
#include <QPainter>
#include <QPropertyAnimation>
#include <QScreen>
#include <QSettings>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QUrl>
#include <QWidget>
#include <QRegularExpression>
#include <QDate>
#include <QResizeEvent>

#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <X11/Xlib.h>
#include <X11/extensions/shape.h>

#include <vector>
#include <functional>

static QString sha1HexForBytes(const QByteArray& b) {
  return QString(QCryptographicHash::hash(b, QCryptographicHash::Sha1).toHex());
}

static QString extFromUrlOrContentType(const QUrl& url, const QByteArray& contentType) {
  const QString pathExt = QFileInfo(url.path()).suffix();
  if (!pathExt.isEmpty() && pathExt.size() <= 10) {
    return "." + pathExt;
  }

  QMimeDatabase db;
  const QMimeType mt = db.mimeTypeForName(QString::fromUtf8(contentType).split(';').first().trimmed());
  if (mt.isValid()) {
    const QStringList exts = mt.suffixes();
    if (!exts.isEmpty()) {
      return "." + exts.first();
    }
  }

  return QString();
}

static bool isHttpUrlString(const QString& s) {
  const QUrl u(s);
  if (!u.isValid()) return false;
  const QString scheme = u.scheme().toLower();
  return scheme == "http" || scheme == "https";
}

static QString findFirstBetween(const QString& s, const QString& a, const QString& b) {
  const int i = s.indexOf(a, 0, Qt::CaseInsensitive);
  if (i < 0) return QString();
  const int j = s.indexOf(b, i + a.size(), Qt::CaseInsensitive);
  if (j < 0) return QString();
  return s.mid(i + a.size(), j - (i + a.size()));
}

static QUrl extractLikelyImageUrl(const QUrl& base, const QString& html) {
  // Very small heuristics: og:image, then first <img src=...>
  QString og = findFirstBetween(html, "property=\"og:image\" content=\"", "\"");
  if (og.isEmpty()) og = findFirstBetween(html, "name=\"og:image\" content=\"", "\"");
  if (!og.isEmpty()) return base.resolved(QUrl(og));

  QString img = findFirstBetween(html, "<img", ">");
  if (!img.isEmpty()) {
    const QString src = findFirstBetween(img, "src=\"", "\"");
    if (!src.isEmpty()) return base.resolved(QUrl(src));
  }
  return {};
}

static QString sha1HexForFile(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return QString();
  QCryptographicHash h(QCryptographicHash::Sha1);
  while (!f.atEnd()) {
    const QByteArray chunk = f.read(1024 * 1024);
    if (chunk.isEmpty()) break;
    h.addData(chunk);
  }
  return QString(h.result().toHex());
}

struct AppConfig {
  struct Profile {
    QString name;
    QString outputDir;
  };

  QString outputDir = "./data";
  QString activeProfile = "default";
  QVector<Profile> profiles = {Profile{"default", "./data"}};
  bool pinned = false;
  int width = 200;
  int height = 400;
  int marginPx = 8;
  qreal opacity = 0.20;
  int fadeMs = 120;
  bool organize = false;
  QString monitor = "middle"; // left|middle|right
};

static QString outputDirForProfileOrFallback(const AppConfig& cfg, const QString& profileName) {
  for (const auto& p : cfg.profiles) {
    if (p.name == profileName) return p.outputDir;
  }
  return cfg.profiles.isEmpty() ? cfg.outputDir : cfg.profiles.first().outputDir;
}

static QString defaultConfigPath() {
  const QString base = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
  QDir().mkpath(base);
  return QDir(base).filePath("config.ini");
}

static AppConfig loadConfigIni(const QString& path) {
  AppConfig cfg;
  QSettings s(path, QSettings::IniFormat);
  cfg.outputDir = s.value("outputDir", cfg.outputDir).toString();
  cfg.activeProfile = s.value("activeProfile", cfg.activeProfile).toString();
  cfg.pinned = s.value("pinned", cfg.pinned).toBool();
  cfg.width = s.value("width", cfg.width).toInt();
  cfg.height = s.value("height", cfg.height).toInt();
  cfg.marginPx = s.value("marginPx", cfg.marginPx).toInt();
  cfg.opacity = s.value("opacity", cfg.opacity).toDouble();
  cfg.fadeMs = s.value("fadeMs", cfg.fadeMs).toInt();
  cfg.organize = s.value("organize", cfg.organize).toBool();
  cfg.monitor = s.value("monitor", cfg.monitor).toString();

  QVector<AppConfig::Profile> profiles;
  const int n = s.beginReadArray("profiles");
  for (int i = 0; i < n; i++) {
    s.setArrayIndex(i);
    AppConfig::Profile p;
    p.name = s.value("name").toString().trimmed();
    p.outputDir = s.value("outputDir").toString().trimmed();
    if (p.name.isEmpty() || p.outputDir.isEmpty()) continue;
    profiles.push_back(p);
  }
  s.endArray();
  if (profiles.isEmpty()) {
    profiles.push_back(AppConfig::Profile{"default", cfg.outputDir});
  }
  cfg.profiles = profiles;
  {
    const QString ap = cfg.activeProfile.trimmed();
    bool found = false;
    for (const auto& p : cfg.profiles) {
      if (p.name == ap) {
        found = true;
        break;
      }
    }
    if (!found) cfg.activeProfile = cfg.profiles.first().name;
  }
  cfg.outputDir = outputDirForProfileOrFallback(cfg, cfg.activeProfile);
  return cfg;
}

static void ensureConfigIni(const QString& path, const AppConfig& cfg) {
  const QFileInfo fi(path);
  QDir().mkpath(fi.dir().absolutePath());
  if (fi.exists()) return;
  QSettings s(path, QSettings::IniFormat);
  s.setValue("outputDir", cfg.outputDir);
  s.setValue("activeProfile", cfg.activeProfile);
  s.setValue("pinned", cfg.pinned);
  s.setValue("width", cfg.width);
  s.setValue("height", cfg.height);
  s.setValue("marginPx", cfg.marginPx);
  s.setValue("opacity", cfg.opacity);
  s.setValue("fadeMs", cfg.fadeMs);
  s.setValue("organize", cfg.organize);
  s.setValue("monitor", cfg.monitor);
  s.beginWriteArray("profiles");
  for (int i = 0; i < cfg.profiles.size(); i++) {
    s.setArrayIndex(i);
    s.setValue("name", cfg.profiles[i].name);
    s.setValue("outputDir", cfg.profiles[i].outputDir);
  }
  s.endArray();
  s.sync();
}

static void saveConfigIni(const QString& path, const AppConfig& cfg) {
  QSettings s(path, QSettings::IniFormat);
  s.setValue("outputDir", cfg.outputDir);
  s.setValue("activeProfile", cfg.activeProfile);
  s.setValue("pinned", cfg.pinned);
  s.setValue("width", cfg.width);
  s.setValue("height", cfg.height);
  s.setValue("marginPx", cfg.marginPx);
  s.setValue("opacity", cfg.opacity);
  s.setValue("fadeMs", cfg.fadeMs);
  s.setValue("organize", cfg.organize);
  s.setValue("monitor", cfg.monitor);
  s.beginWriteArray("profiles");
  for (int i = 0; i < cfg.profiles.size(); i++) {
    s.setArrayIndex(i);
    s.setValue("name", cfg.profiles[i].name);
    s.setValue("outputDir", cfg.profiles[i].outputDir);
  }
  s.endArray();
  s.sync();
}

class DropOverlay final : public QWidget {
  Q_OBJECT
  Q_PROPERTY(qreal paintAlpha READ paintAlpha WRITE setPaintAlpha)

public:
  enum class SaveOutcome { Saved, Duplicate, Failed };

  DropOverlay(QString outputDir, QSize size, int marginPx, qreal visibleOpacity, int fadeMs)
      : outputDir_(std::move(outputDir)),
        size_(size),
        marginPx_(marginPx),
        visibleOpacity_(visibleOpacity),
        anim_(new QPropertyAnimation(this, "paintAlpha", this)),
        net_(new QNetworkAccessManager(this)) {
    x11Display_ = XOpenDisplay(nullptr);
    setAcceptDrops(true);

    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_NoSystemBackground, true);

    anim_->setDuration(fadeMs);
    anim_->setEasingCurve(QEasingCurve::InOutQuad);
    connect(anim_, &QPropertyAnimation::finished, this, [this]() {
      if (hideWhenZero_ && paintAlpha_ <= 0.01) {
        paintAlpha_ = 0.0;
        hideWhenZero_ = false;
        hide();
      }
    });

    resize(size_);
    moveToMiddleScreenBottomRight();

    // Avoid relying on compositor-wide window opacity; draw our own alpha.
    setWindowOpacity(1.0);
    show();
    // Ensure native window exists before manipulating input shape.
    (void)winId();
    setPaintAlpha(0.0);
  }

  ~DropOverlay() override {
    if (x11Display_) {
      XCloseDisplay(x11Display_);
      x11Display_ = nullptr;
    }
  }

  void setOutputDir(const QString& dir) { outputDir_ = dir; }
  const QString& outputDir() const { return outputDir_; }

  void setOverlaySize(const QSize& s) {
    size_ = s;
    resize(size_);
    moveToMiddleScreenBottomRight();
  }
  QSize overlaySize() const { return size_; }

  void setMarginPx(int px) {
    marginPx_ = px;
    moveToMiddleScreenBottomRight();
  }
  int marginPx() const { return marginPx_; }

  void setMonitorMode(const QString& mode) {
    monitorMode_ = mode;
    moveToMiddleScreenBottomRight();
  }
  QString monitorMode() const { return monitorMode_; }

  void setVisibleOpacity(qreal o) { visibleOpacity_ = o; }
  qreal visibleOpacity() const { return visibleOpacity_; }

  void setFadeMs(int ms) { anim_->setDuration(ms); }
  int fadeMs() const { return anim_->duration(); }

  qreal paintAlpha() const { return paintAlpha_; }

  void setPaintAlpha(qreal a) {
    if (a < 0.0) a = 0.0;
    if (a > 1.0) a = 1.0;
    if (qFuzzyCompare(paintAlpha_, a)) return;
    paintAlpha_ = a;
    if (paintAlpha_ > 0.0) {
      raise();
    }
    const bool interactive = paintAlpha_ > 0.01;
    setAttribute(Qt::WA_TransparentForMouseEvents, !interactive);
    setAcceptDrops(interactive);
    setInputRegionInteractive(interactive);
    update();
  }

  void setHotkeyVisible(bool visible) {
    if (desiredVisible_ == visible) return;
    desiredVisible_ = visible;
    const qreal target = visible ? visibleOpacity_ : 0.0;
    if (visible && !isVisible()) {
      show();
      raise();
    }
    hideWhenZero_ = !visible;
    anim_->stop();
    anim_->setStartValue(paintAlpha_);
    anim_->setEndValue(target);
    anim_->start();
  }

  bool isPinned() const { return pinned_; }
  void setPinned(bool pinned) {
    pinned_ = pinned;
    if (pinned_) {
      setHotkeyVisible(true);
    } else {
      setHotkeyVisible(false);
    }
  }

  void flashOk() {
    feedbackColor_ = QColor(0, 180, 0);
    feedbackAlpha_ = 0.85;
    if (feedbackTimer_) {
      feedbackTimer_->stop();
    } else {
      feedbackTimer_ = new QTimer(this);
      feedbackTimer_->setSingleShot(true);
      connect(feedbackTimer_, &QTimer::timeout, this, [this]() {
        feedbackAlpha_ = 0.0;
        update();
      });
    }
    feedbackTimer_->start(650);
    update();
  }

  void flashDup() {
    feedbackColor_ = QColor(200, 140, 0);
    feedbackAlpha_ = 0.75;
    if (feedbackTimer_) {
      feedbackTimer_->stop();
    } else {
      feedbackTimer_ = new QTimer(this);
      feedbackTimer_->setSingleShot(true);
      connect(feedbackTimer_, &QTimer::timeout, this, [this]() {
        feedbackAlpha_ = 0.0;
        update();
      });
    }
    feedbackTimer_->start(500);
    update();
  }

protected:
  void paintEvent(QPaintEvent*) override {
    if (paintAlpha_ <= 0.0) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    QColor c(0, 0, 0, int(255.0 * paintAlpha_));
    p.setBrush(c);
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(rect(), 8, 8);

    if (feedbackAlpha_ > 0.0) {
      QColor fc = feedbackColor_;
      fc.setAlpha(int(255.0 * feedbackAlpha_));
      p.setBrush(fc);
      p.drawRoundedRect(rect(), 8, 8);
    }

    if (!profileName_.trimmed().isEmpty()) {
      QFont f = p.font();
      f.setBold(true);
      f.setPointSizeF(std::max(10.0, f.pointSizeF() * 1.15));
      p.setFont(f);

      QFontMetrics fm(p.font());
      const QString text = fm.elidedText(profileName_.trimmed(), Qt::ElideRight, width() - 24);
      QColor tc(255, 255, 255, int(150.0 * paintAlpha_));
      p.setPen(tc);
      p.drawText(rect().adjusted(12, 12, -12, -12), Qt::AlignCenter, text);
    }
  }

  void dragEnterEvent(QDragEnterEvent* event) override {
    event->acceptProposedAction();
  }

  void dropEvent(QDropEvent* event) override {
    const QMimeData* md = event->mimeData();
    (void)handleMime(md, /*clipboard=*/false);
    event->acceptProposedAction();
  }

  void resizeEvent(QResizeEvent* ev) override {
    QWidget::resizeEvent(ev);
    if (inputRegionInteractive_) {
      setInputRegionInteractive(true);
    }
  }

  void contextMenuEvent(QContextMenuEvent* ev) override {
    if (paintAlpha_ <= 0.01) {
      ev->ignore();
      return;
    }
    if (contextMenu_) {
      contextMenu_->popup(ev->globalPos());
      ev->accept();
      return;
    }
    ev->ignore();
  }

public:
  void setContextMenu(QMenu* menu) { contextMenu_ = menu; }
  void setOrganize(bool on) { organize_ = on; }
  bool organize() const { return organize_; }
  void setProfileName(QString name) {
    if (profileName_ == name) return;
    profileName_ = std::move(name);
    update();
  }

  SaveOutcome saveClipboardNow() {
    const QClipboard* cb = QGuiApplication::clipboard();
    if (!cb) return SaveOutcome::Failed;
    const QMimeData* md = cb->mimeData();
    if (!md) return SaveOutcome::Failed;
    return handleMime(md, /*clipboard=*/true);
  }

private:
  bool isUploadMode() const { return isHttpUrlString(outputDir_); }

  void setInputRegionInteractive(bool interactive) {
    if (inputRegionInteractive_ == interactive && inputRegionInitialized_) {
      return;
    }

    Display* dpy = x11Display_;
    if (!dpy) {
      inputRegionInteractive_ = interactive;
      inputRegionInitialized_ = true;
      return;
    }

    int shapeEventBase = 0;
    int shapeErrorBase = 0;
    if (!XShapeQueryExtension(dpy, &shapeEventBase, &shapeErrorBase)) {
      inputRegionInteractive_ = interactive;
      inputRegionInitialized_ = true;
      return;
    }

    const Window w = static_cast<Window>(winId());

    if (!interactive) {
      // Empty input region => click-through.
      XShapeCombineMask(dpy, w, ShapeInput, 0, 0, None, ShapeSet);
    } else {
      XRectangle rect;
      rect.x = 0;
      rect.y = 0;
      rect.width = static_cast<unsigned short>(width());
      rect.height = static_cast<unsigned short>(height());
      XShapeCombineRectangles(dpy, w, ShapeInput, 0, 0, &rect, 1, ShapeSet, 0);
    }

    XFlush(dpy);
    inputRegionInteractive_ = interactive;
    inputRegionInitialized_ = true;
  }

  void moveToMiddleScreenBottomRight() {
    const QList<QScreen*> screens = QGuiApplication::screens();
    if (screens.isEmpty()) return;

    // Choose middle screen by X position.
    QList<QScreen*> sorted = screens;
    std::sort(sorted.begin(), sorted.end(), [](QScreen* a, QScreen* b) {
      return a->geometry().x() < b->geometry().x();
    });
    const QString mode = monitorMode_.toLower().trimmed();
    QScreen* screen = nullptr;
    if (mode == "left") {
      screen = sorted.first();
    } else if (mode == "right") {
      screen = sorted.last();
    } else {
      screen = sorted[sorted.size() / 2];
    }
    const QRect wa = screen->availableGeometry();

    const int x = wa.x() + wa.width() - width() - marginPx_;
    const int y = wa.y() + wa.height() - height() - marginPx_;
    move(x, y);
  }

  QString classifyCategoryForExt(const QString& ext) const {
    QMimeDatabase db;
    const QMimeType mt = db.mimeTypeForFile("x" + ext, QMimeDatabase::MatchExtension);
    const QString name = mt.name().toLower();
    if (name.startsWith("image/")) return "images";
    if (name.startsWith("video/")) return "video";
    if (name.startsWith("audio/")) return "audio";
    if (name == "application/pdf" || name.startsWith("text/")) return "docs";
    return "other";
  }

  QString baseOutputDirForExt(const QString& ext) const {
    if (!organize_) return outputDir_;
    const QString cat = classifyCategoryForExt(ext);
    return QDir(outputDir_).filePath(cat);
  }

  static QString shardedSubdirForHash(const QString& sha1hex) {
    const QString a = sha1hex.size() >= 2 ? sha1hex.left(2) : "00";
    const QString b = sha1hex.size() >= 4 ? sha1hex.mid(2, 2) : "00";
    return a + "/" + b;
  }

  QString existingHashedPath(const QString& sha1hex, const QString& ext) const {
    const QString baseDir = baseOutputDirForExt(ext);
    const QString filename = sha1hex + ext;
    const QString unsharded = QDir(baseDir).filePath(filename);
    if (QFileInfo::exists(unsharded)) return unsharded;

    if (!organize_) return QString();

    const QString sharded = QDir(QDir(baseDir).filePath(shardedSubdirForHash(sha1hex))).filePath(filename);
    if (QFileInfo::exists(sharded)) return sharded;
    return QString();
  }

  QString makeHashedDestPath(const QString& sha1hex, const QString& ext) {
    const QString baseDir = baseOutputDirForExt(ext);
    const QString filename = sha1hex + ext;
    if (!organize_) {
      QDir().mkpath(baseDir);
      return QDir(baseDir).filePath(filename);
    }

    const QString shardDir = QDir(baseDir).filePath(shardedSubdirForHash(sha1hex));
    QDir().mkpath(shardDir);
    return QDir(shardDir).filePath(filename);
  }

  void uploadBytesDeduped(const QByteArray& data, QString ext) {
    if (ext.isEmpty()) ext = ".bin";
    const QString sha1 = sha1HexForBytes(data);
    if (sha1.isEmpty()) {
      flashErr();
      return;
    }

    QUrl endpoint(outputDir_);
    if (!endpoint.isValid()) {
      flashErr();
      return;
    }

    auto* multi = new QHttpMultiPart(QHttpMultiPart::FormDataType);

    QHttpPart filePart;
    const QString filename = sha1 + ext;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QVariant(QString("form-data; name=\"file\"; filename=\"%1\"").arg(filename)));
    {
      QMimeDatabase db;
      const QMimeType mt = db.mimeTypeForFile("x" + ext, QMimeDatabase::MatchExtension);
      if (mt.isValid()) filePart.setHeader(QNetworkRequest::ContentTypeHeader, mt.name());
    }
    auto* buf = new QBuffer(multi);
    buf->setData(data);
    buf->open(QIODevice::ReadOnly);
    filePart.setBodyDevice(buf);
    multi->append(filePart);

    auto addField = [&](const QString& name, const QString& value) {
      QHttpPart p;
      p.setHeader(QNetworkRequest::ContentDispositionHeader, QVariant(QString("form-data; name=\"%1\"").arg(name)));
      p.setBody(value.toUtf8());
      multi->append(p);
    };
    addField("sha1", sha1);
    addField("ext", ext);
    addField("category", classifyCategoryForExt(ext));
    addField("date", QDate::currentDate().toString("yyyy-MM-dd"));

    QNetworkRequest req(endpoint);
    req.setHeader(QNetworkRequest::UserAgentHeader, "qt-dropbox/1.0");
    req.setRawHeader("X-Content-SHA1", sha1.toUtf8());
    req.setRawHeader("X-Filename", filename.toUtf8());

    QNetworkReply* reply = net_->post(req, multi);
    multi->setParent(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
      const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      const bool ok = (reply->error() == QNetworkReply::NoError) && status >= 200 && status < 300;
      reply->deleteLater();
      if (ok) {
        flashOk();
        return;
      }
      if (status == 409 || status == 412) {
        flashDup();
        return;
      }
      flashErr();
    });
  }

  void uploadLocalFileDeduped(const QString& src, QString ext, const QString& sha1) {
    if (ext.isEmpty()) ext = ".bin";
    if (sha1.isEmpty()) {
      flashErr();
      return;
    }

    QUrl endpoint(outputDir_);
    if (!endpoint.isValid()) {
      flashErr();
      return;
    }

    auto* multi = new QHttpMultiPart(QHttpMultiPart::FormDataType);

    QHttpPart filePart;
    const QString filename = sha1 + ext;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QVariant(QString("form-data; name=\"file\"; filename=\"%1\"").arg(filename)));
    {
      QMimeDatabase db;
      const QMimeType mt = db.mimeTypeForFile("x" + ext, QMimeDatabase::MatchExtension);
      if (mt.isValid()) filePart.setHeader(QNetworkRequest::ContentTypeHeader, mt.name());
    }
    auto* f = new QFile(src, multi);
    if (!f->open(QIODevice::ReadOnly)) {
      f->deleteLater();
      multi->deleteLater();
      flashErr();
      return;
    }
    filePart.setBodyDevice(f);
    multi->append(filePart);

    auto addField = [&](const QString& name, const QString& value) {
      QHttpPart p;
      p.setHeader(QNetworkRequest::ContentDispositionHeader, QVariant(QString("form-data; name=\"%1\"").arg(name)));
      p.setBody(value.toUtf8());
      multi->append(p);
    };
    addField("sha1", sha1);
    addField("ext", ext);
    addField("category", classifyCategoryForExt(ext));
    addField("date", QDate::currentDate().toString("yyyy-MM-dd"));

    QNetworkRequest req(endpoint);
    req.setHeader(QNetworkRequest::UserAgentHeader, "qt-dropbox/1.0");
    req.setRawHeader("X-Content-SHA1", sha1.toUtf8());
    req.setRawHeader("X-Filename", filename.toUtf8());

    QNetworkReply* reply = net_->post(req, multi);
    multi->setParent(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
      const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      const bool ok = (reply->error() == QNetworkReply::NoError) && status >= 200 && status < 300;
      reply->deleteLater();
      if (ok) {
        flashOk();
        return;
      }
      if (status == 409 || status == 412) {
        flashDup();
        return;
      }
      flashErr();
    });
  }

  SaveOutcome saveBytesDeduped(const QByteArray& data, const QString& ext) {
    const QString sha1 = sha1HexForBytes(data);
    if (sha1.isEmpty()) return SaveOutcome::Failed;
    if (!existingHashedPath(sha1, ext).isEmpty()) return SaveOutcome::Duplicate;
    const QString dest = makeHashedDestPath(sha1, ext);
    QFile f(dest);
    if (!f.open(QIODevice::WriteOnly)) return SaveOutcome::Failed;
    const qint64 written = f.write(data);
    f.close();
    if (written != data.size()) return SaveOutcome::Failed;
    return SaveOutcome::Saved;
  }

  void downloadUrl(const QUrl& url, int depth = 0) {
    if (!url.isValid()) return;

    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, "qt-dropbox/1.0");
    req.setRawHeader("Accept", "image/avif,image/webp,image/*,*/*;q=0.8");

    QNetworkReply* reply = net_->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, url, depth]() {
      const QByteArray contentType = reply->header(QNetworkRequest::ContentTypeHeader).toByteArray();
      const QByteArray body = reply->readAll();
      reply->deleteLater();

      if (body.isEmpty()) return;

      const QString ct = QString::fromUtf8(contentType).toLower();
      if (ct.startsWith("text/html") && depth < 1) {
        const QUrl img = extractLikelyImageUrl(url, QString::fromUtf8(body));
        if (img.isValid()) {
          downloadUrl(img, depth + 1);
          return;
        }
      }

      const QString ext = extFromUrlOrContentType(url, contentType);
      if (isUploadMode()) {
        uploadBytesDeduped(body, ext);
        return;
      }

      const SaveOutcome outcome = saveBytesDeduped(body, ext);
      if (outcome == SaveOutcome::Saved) flashOk();
      else if (outcome == SaveOutcome::Duplicate) flashDup();
      else flashErr();
    });
  }

  bool handleText(const QString& text) {
    bool any = false;
    const QStringList tokens = text.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
    for (const QString& t : tokens) {
      const QUrl u(t);
      if (!u.isValid()) continue;
      if (u.scheme() == "http" || u.scheme() == "https") {
        any = true;
        downloadUrl(u);
      } else if (u.scheme() == "data") {
        any = true;
        const QByteArray b = QByteArray::fromPercentEncoding(u.toEncoded());
        // Minimal: just save the full data URL bytes (better than losing it).
        const SaveOutcome outcome = saveBytesDeduped(b, ".txt");
        if (outcome == SaveOutcome::Saved) flashOk();
        else if (outcome == SaveOutcome::Duplicate) flashDup();
        else flashErr();
      }
    }
    return any;
  }

  SaveOutcome handleMime(const QMimeData* md, bool clipboard) {
    if (!md) return SaveOutcome::Failed;
    SaveOutcome last = SaveOutcome::Failed;

    if (md->hasUrls()) {
      for (const QUrl& u : md->urls()) {
        if (u.isLocalFile()) {
          const QString src = u.toLocalFile();
          const QString ext = QFileInfo(src).suffix().isEmpty() ? "" : "." + QFileInfo(src).suffix();
          const QString sha1 = sha1HexForFile(src);
          if (sha1.isEmpty()) continue;
          if (isUploadMode()) {
            uploadLocalFileDeduped(src, ext, sha1);
            last = SaveOutcome::Saved; // async
          } else {
            if (!existingHashedPath(sha1, ext).isEmpty()) {
              flashDup();
              last = SaveOutcome::Duplicate;
              continue;
            }
            const QString dest = makeHashedDestPath(sha1, ext);
            if (QFile::copy(src, dest)) {
              flashOk();
              last = SaveOutcome::Saved;
            } else {
              flashErr();
              last = SaveOutcome::Failed;
            }
          }
        } else if (u.scheme() == "http" || u.scheme() == "https") {
          last = SaveOutcome::Saved; // async; treat as handled
          downloadUrl(u);
        } else if (u.scheme() == "data") {
          if (isUploadMode()) {
            uploadBytesDeduped(u.toEncoded(), ".txt");
            last = SaveOutcome::Saved; // async
          } else {
            const SaveOutcome outcome = saveBytesDeduped(u.toEncoded(), ".txt");
            if (outcome == SaveOutcome::Saved) flashOk();
            else if (outcome == SaveOutcome::Duplicate) flashDup();
            else flashErr();
            last = outcome;
          }
        }
      }
      return last;
    }

    if (md->hasImage()) {
      const QImage img = qvariant_cast<QImage>(md->imageData());
      QByteArray bytes;
      QBuffer buf(&bytes);
      buf.open(QIODevice::WriteOnly);
      img.save(&buf, "PNG");
      if (isUploadMode()) {
        uploadBytesDeduped(bytes, ".png");
        return SaveOutcome::Saved; // async
      } else {
        const SaveOutcome outcome = saveBytesDeduped(bytes, ".png");
        if (outcome == SaveOutcome::Saved) flashOk();
        else if (outcome == SaveOutcome::Duplicate) flashDup();
        else flashErr();
        return outcome;
      }
    }

    if (md->hasHtml()) {
      const bool any = handleText(md->html());
      if (!any && clipboard) {
        const QByteArray b = md->html().toUtf8();
        if (isUploadMode()) {
          uploadBytesDeduped(b, ".html");
          last = SaveOutcome::Saved; // async
        } else {
          last = saveBytesDeduped(b, ".html");
          if (last == SaveOutcome::Saved) flashOk();
          else if (last == SaveOutcome::Duplicate) flashDup();
          else flashErr();
        }
      } else {
        last = any ? SaveOutcome::Saved : SaveOutcome::Failed;
      }
      return last;
    }

    if (md->hasText()) {
      const bool any = handleText(md->text());
      if (!any && clipboard) {
        const QByteArray b = md->text().toUtf8();
        if (isUploadMode()) {
          uploadBytesDeduped(b, ".txt");
          last = SaveOutcome::Saved; // async
        } else {
          last = saveBytesDeduped(b, ".txt");
          if (last == SaveOutcome::Saved) flashOk();
          else if (last == SaveOutcome::Duplicate) flashDup();
          else flashErr();
        }
      } else {
        last = any ? SaveOutcome::Saved : SaveOutcome::Failed;
      }
      return last;
    }

    return last;
  }

  void flashErr() {
    feedbackColor_ = QColor(170, 0, 0);
    feedbackAlpha_ = 0.75;
    if (feedbackTimer_) {
      feedbackTimer_->stop();
    } else {
      feedbackTimer_ = new QTimer(this);
      feedbackTimer_->setSingleShot(true);
      connect(feedbackTimer_, &QTimer::timeout, this, [this]() {
        feedbackAlpha_ = 0.0;
        update();
      });
    }
    feedbackTimer_->start(650);
    update();
  }

  QString outputDir_;
  QSize size_;
  int marginPx_;
  qreal visibleOpacity_;
  qreal paintAlpha_ = 0.0;
  QPropertyAnimation* anim_;
  QNetworkAccessManager* net_;
  QMenu* contextMenu_ = nullptr;
  bool inputRegionInteractive_ = true;
  bool inputRegionInitialized_ = false;
  Display* x11Display_ = nullptr;
  bool hideWhenZero_ = false;
  bool desiredVisible_ = false;
  bool pinned_ = false;
  bool organize_ = false;
  QString profileName_ = "default";
  QString monitorMode_ = "middle";
  QColor feedbackColor_ = QColor(0, 180, 0);
  qreal feedbackAlpha_ = 0.0;
  QTimer* feedbackTimer_ = nullptr;
};

class SettingsDialog final : public QDialog {
public:
  SettingsDialog(const AppConfig& cfg, bool pinned, QWidget* parent = nullptr) : QDialog(parent) {
    setWindowTitle("qt-dropbox settings");
    setModal(true);

    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout();

    profiles_ = cfg.profiles;
    activeProfile_ = cfg.activeProfile;
    if (profiles_.isEmpty()) profiles_.push_back(AppConfig::Profile{"default", cfg.outputDir});
    if (activeProfile_.trimmed().isEmpty()) activeProfile_ = profiles_.first().name;

    profileCombo_ = new QComboBox(this);
    for (const auto& p : profiles_) profileCombo_->addItem(p.name, p.name);
    {
      const int idx = profileCombo_->findData(activeProfile_);
      if (idx >= 0) profileCombo_->setCurrentIndex(idx);
    }
    auto* addProfileBtn = new QPushButton("Add…", this);
    auto* removeProfileBtn = new QPushButton("Remove", this);
    auto* profRow = new QHBoxLayout();
    profRow->addWidget(profileCombo_);
    profRow->addWidget(addProfileBtn);
    profRow->addWidget(removeProfileBtn);
    auto* profRowWrap = new QWidget(this);
    profRowWrap->setLayout(profRow);
    form->addRow("Profile", profRowWrap);

    outputDirEdit_ = new QLineEdit(cfg.outputDir, this);
    auto* browseBtn = new QPushButton("Browse…", this);
    auto* outRow = new QHBoxLayout();
    outRow->addWidget(outputDirEdit_);
    outRow->addWidget(browseBtn);
    auto* outRowWrap = new QWidget(this);
    outRowWrap->setLayout(outRow);
    form->addRow("Output directory", outRowWrap);

    widthSpin_ = new QSpinBox(this);
    widthSpin_->setRange(50, 4000);
    widthSpin_->setValue(cfg.width);
    form->addRow("Width", widthSpin_);

    heightSpin_ = new QSpinBox(this);
    heightSpin_->setRange(50, 4000);
    heightSpin_->setValue(cfg.height);
    form->addRow("Height", heightSpin_);

    marginSpin_ = new QSpinBox(this);
    marginSpin_->setRange(0, 200);
    marginSpin_->setValue(cfg.marginPx);
    form->addRow("Margin", marginSpin_);

    opacitySpin_ = new QDoubleSpinBox(this);
    opacitySpin_->setRange(0.01, 1.0);
    opacitySpin_->setSingleStep(0.05);
    opacitySpin_->setDecimals(2);
    opacitySpin_->setValue(cfg.opacity);
    form->addRow("Opacity", opacitySpin_);

    fadeSpin_ = new QSpinBox(this);
    fadeSpin_->setRange(0, 2000);
    fadeSpin_->setValue(cfg.fadeMs);
    form->addRow("Fade ms", fadeSpin_);

    monitorCombo_ = new QComboBox(this);
    monitorCombo_->addItem("Left", "left");
    monitorCombo_->addItem("Middle", "middle");
    monitorCombo_->addItem("Right", "right");
    {
      const int idx = monitorCombo_->findData(cfg.monitor.toLower().trimmed());
      if (idx >= 0) monitorCombo_->setCurrentIndex(idx);
    }
    form->addRow("Monitor", monitorCombo_);

    organizeCheck_ = new QCheckBox("Organize into subfolders", this);
    organizeCheck_->setChecked(cfg.organize);
    form->addRow("", organizeCheck_);

    pinnedCheck_ = new QCheckBox("Always Visible", this);
    pinnedCheck_->setChecked(pinned);
    form->addRow("", pinnedCheck_);

    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);

    connect(browseBtn, &QPushButton::clicked, this, [&]() {
      const QString dir = QFileDialog::getExistingDirectory(this, "Select output directory", outputDirEdit_->text());
      if (!dir.isEmpty()) {
        outputDirEdit_->setText(dir);
        saveCurrentProfileDirFromUi();
      }
    });
    connect(outputDirEdit_, &QLineEdit::editingFinished, this, [&]() { saveCurrentProfileDirFromUi(); });
    connect(profileCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [&](int) {
      loadSelectedProfileDirIntoUi();
    });
    connect(addProfileBtn, &QPushButton::clicked, this, [&]() {
      bool ok = false;
      const QString name =
          QInputDialog::getText(this, "New Profile", "Profile name:", QLineEdit::Normal, "", &ok).trimmed();
      if (!ok || name.isEmpty()) return;
      for (const auto& p : profiles_) {
        if (p.name == name) return;
      }
      saveCurrentProfileDirFromUi();
      AppConfig::Profile p;
      p.name = name;
      p.outputDir = outputDirEdit_->text().trimmed();
      if (p.outputDir.isEmpty()) p.outputDir = "./data";
      profiles_.push_back(p);
      profileCombo_->addItem(p.name, p.name);
      profileCombo_->setCurrentIndex(profileCombo_->count() - 1);
    });
    connect(removeProfileBtn, &QPushButton::clicked, this, [&]() {
      if (profiles_.size() <= 1) return;
      const int idx = profileCombo_->currentIndex();
      if (idx < 0 || idx >= profiles_.size()) return;
      profiles_.removeAt(idx);
      profileCombo_->removeItem(idx);
      profileCombo_->setCurrentIndex(0);
    });
    loadSelectedProfileDirIntoUi();
    connect(buttons->button(QDialogButtonBox::Cancel), &QPushButton::clicked, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Ok), &QPushButton::clicked, this, [&]() {
      if (applyHandler_) applyHandler_(readConfig(), pinnedCheck_->isChecked());
      accept();
    });
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, [&]() {
      if (applyHandler_) applyHandler_(readConfig(), pinnedCheck_->isChecked());
    });
  }

  void setApplyHandler(std::function<void(const AppConfig&, bool)> handler) {
    applyHandler_ = std::move(handler);
  }

  AppConfig readConfig() {
    AppConfig cfg;
    saveCurrentProfileDirFromUi();
    cfg.profiles = profiles_;
    cfg.activeProfile = profileCombo_->currentData().toString();
    if (cfg.activeProfile.trimmed().isEmpty() && !cfg.profiles.isEmpty()) cfg.activeProfile = cfg.profiles.first().name;
    cfg.outputDir = outputDirForProfileOrFallback(cfg, cfg.activeProfile).trimmed();
    cfg.width = widthSpin_->value();
    cfg.height = heightSpin_->value();
    cfg.marginPx = marginSpin_->value();
    cfg.opacity = opacitySpin_->value();
    cfg.fadeMs = fadeSpin_->value();
    cfg.organize = organizeCheck_->isChecked();
    cfg.monitor = monitorCombo_->currentData().toString();
    return cfg;
  }

  bool pinnedChecked() const { return pinnedCheck_->isChecked(); }

private:
  void loadSelectedProfileDirIntoUi() {
    const QString name = profileCombo_->currentData().toString();
    for (const auto& p : profiles_) {
      if (p.name == name) {
        outputDirEdit_->setText(p.outputDir);
        return;
      }
    }
    if (!profiles_.isEmpty()) outputDirEdit_->setText(profiles_.first().outputDir);
  }

  void saveCurrentProfileDirFromUi() {
    const QString name = profileCombo_->currentData().toString();
    const QString dir = outputDirEdit_->text().trimmed();
    if (name.trimmed().isEmpty() || dir.isEmpty()) return;
    for (auto& p : profiles_) {
      if (p.name == name) {
        p.outputDir = dir;
        return;
      }
    }
  }

  QComboBox* profileCombo_ = nullptr;
  QLineEdit* outputDirEdit_ = nullptr;
  QSpinBox* widthSpin_ = nullptr;
  QSpinBox* heightSpin_ = nullptr;
  QSpinBox* marginSpin_ = nullptr;
  QDoubleSpinBox* opacitySpin_ = nullptr;
  QSpinBox* fadeSpin_ = nullptr;
  QComboBox* monitorCombo_ = nullptr;
  QCheckBox* organizeCheck_ = nullptr;
  QCheckBox* pinnedCheck_ = nullptr;
  QVector<AppConfig::Profile> profiles_;
  QString activeProfile_;
  std::function<void(const AppConfig&, bool)> applyHandler_;
};

class X11HotkeyHold final : public QObject {
  Q_OBJECT

public:
  explicit X11HotkeyHold(QObject* parent = nullptr) : QObject(parent) {
    display_ = XOpenDisplay(nullptr);
    if (!display_) return;

    // KDE often uses "Meta" for the Windows key. Accept either Super or Meta.
    superLike_.push_back(XKeysymToKeycode(display_, XK_Super_L));
    superLike_.push_back(XKeysymToKeycode(display_, XK_Super_R));
    superLike_.push_back(XKeysymToKeycode(display_, XK_Meta_L));
    superLike_.push_back(XKeysymToKeycode(display_, XK_Meta_R));

    ctrl_.push_back(XKeysymToKeycode(display_, XK_Control_L));
    ctrl_.push_back(XKeysymToKeycode(display_, XK_Control_R));

    v_ = XKeysymToKeycode(display_, XK_v);
    if (v_ == 0) v_ = XKeysymToKeycode(display_, XK_V);

    // "Screen lock" toggle key (commonly meant as Scroll Lock).
    scrollLockAtom_ = XInternAtom(display_, "Scroll Lock", True);
    if (scrollLockAtom_ == None) {
      scrollLockAtom_ = XInternAtom(display_, "Scroll_Lock", True);
    }
  }

  ~X11HotkeyHold() override {
    if (display_) XCloseDisplay(display_);
  }

  bool isValid() const { return display_ != nullptr; }

  bool isHeld() const {
    if (!display_) return false;
    unsigned char keys[32] = {0};
    XQueryKeymap(display_, reinterpret_cast<char*>(keys));
    const auto down = [&](KeyCode kc) -> bool {
      if (kc == 0) return false;
      return (keys[kc / 8] & (1u << (kc % 8))) != 0;
    };
    const auto anyDown = [&](const std::vector<KeyCode>& list) -> bool {
      for (const KeyCode kc : list) {
        if (down(kc)) return true;
      }
      return false;
    };
    return anyDown(superLike_) && anyDown(ctrl_);
  }

  bool isVDown() const {
    if (!display_) return false;
    unsigned char keys[32] = {0};
    XQueryKeymap(display_, reinterpret_cast<char*>(keys));
    if (v_ == 0) return false;
    return (keys[v_ / 8] & (1u << (v_ % 8))) != 0;
  }

  bool isScrollLockOn() const {
    if (!display_ || scrollLockAtom_ == None) return false;
    Bool state = False;
    int indicator = 0;
    // XkbGetNamedIndicator returns the indicator index + current state.
    if (XkbGetNamedIndicator(display_, scrollLockAtom_, &indicator, &state, nullptr, nullptr) != True) {
      return false;
    }
    return state == True;
  }

private:
  Display* display_ = nullptr;
  std::vector<KeyCode> superLike_;
  std::vector<KeyCode> ctrl_;
  KeyCode v_ = 0;
  Atom scrollLockAtom_ = None;
};

int main(int argc, char** argv) {
  QApplication app(argc, argv);

  QCommandLineParser parser;
  parser.addHelpOption();
  QCommandLineOption configOpt("config", "Path to config.ini.", "path", defaultConfigPath());
  QCommandLineOption outOpt("output-dir", "Directory to save dropped files (overrides config).", "dir");
  QCommandLineOption wOpt("width", "Overlay width (overrides config).", "px");
  QCommandLineOption hOpt("height", "Overlay height (overrides config).", "px");
  QCommandLineOption mOpt("margin", "Margin from bottom-right (overrides config).", "px");
  QCommandLineOption oOpt("opacity", "Visible opacity while holding keys (overrides config).", "0..1");
  QCommandLineOption fOpt("fade-ms", "Fade duration in ms (overrides config).", "ms");
  QCommandLineOption forceOpt("force-visible", "Force the overlay visible (ignores hotkey).");
  QCommandLineOption logOpt("log-hotkey", "Log hotkey state changes to stderr.");
  QCommandLineOption openCfgOpt("open-config", "Open the config file in your default editor.");
  parser.addOption(configOpt);
  parser.addOption(outOpt);
  parser.addOption(wOpt);
  parser.addOption(hOpt);
  parser.addOption(mOpt);
  parser.addOption(oOpt);
  parser.addOption(fOpt);
  parser.addOption(forceOpt);
  parser.addOption(logOpt);
  parser.addOption(openCfgOpt);
  parser.process(app);

  const QString cfgPath = parser.value(configOpt);
  AppConfig cfg = loadConfigIni(cfgPath);
  ensureConfigIni(cfgPath, cfg);
  if (parser.isSet(outOpt)) cfg.outputDir = parser.value(outOpt);
  if (parser.isSet(wOpt)) cfg.width = parser.value(wOpt).toInt();
  if (parser.isSet(hOpt)) cfg.height = parser.value(hOpt).toInt();
  if (parser.isSet(mOpt)) cfg.marginPx = parser.value(mOpt).toInt();
  if (parser.isSet(oOpt)) cfg.opacity = parser.value(oOpt).toDouble();
  if (parser.isSet(fOpt)) cfg.fadeMs = parser.value(fOpt).toInt();

  if (parser.isSet(openCfgOpt)) {
    QDesktopServices::openUrl(QUrl::fromLocalFile(cfgPath));
  }

  const bool forceVisible = parser.isSet(forceOpt);
  const bool logHotkey = parser.isSet(logOpt);

  DropOverlay overlay(cfg.outputDir, QSize(cfg.width, cfg.height), cfg.marginPx, cfg.opacity, cfg.fadeMs);
  overlay.setOrganize(cfg.organize);
  overlay.setProfileName(cfg.activeProfile);
  overlay.setMonitorMode(cfg.monitor);
  overlay.setPinned(cfg.pinned);

  QSystemTrayIcon tray;
  tray.setIcon(QIcon::fromTheme("document-save"));
  tray.setToolTip("qt-dropbox running");
  QMenu menu;
  QAction pin("Always Visible", &menu);
  pin.setCheckable(true);
  pin.setChecked(cfg.pinned);
  QObject::connect(&pin, &QAction::toggled, &app, [&](bool on) {
    overlay.setPinned(on);
    cfg.pinned = on;
    saveConfigIni(cfgPath, cfg);
  });
  menu.addAction(&pin);

  QAction organize("Organize into subfolders", &menu);
  organize.setCheckable(true);
  organize.setChecked(cfg.organize);
  QObject::connect(&organize, &QAction::toggled, &app, [&](bool on) {
    overlay.setOrganize(on);
    cfg.organize = on;
    saveConfigIni(cfgPath, cfg);
  });
  menu.addAction(&organize);

  QMenu profilesMenu("Profiles", &menu);
  QActionGroup profilesGroup(&menu);
  profilesGroup.setExclusive(true);
  auto rebuildProfilesMenu = [&]() {
    for (QAction* a : profilesGroup.actions()) {
      profilesGroup.removeAction(a);
    }
    profilesMenu.clear();
    for (const auto& p : cfg.profiles) {
      auto* a = new QAction(p.name, &profilesMenu);
      a->setCheckable(true);
      a->setChecked(p.name == cfg.activeProfile);
      a->setData(p.name);
      profilesGroup.addAction(a);
      QObject::connect(a, &QAction::triggered, &app, [&, name = p.name]() {
        cfg.activeProfile = name;
        cfg.outputDir = outputDirForProfileOrFallback(cfg, cfg.activeProfile);
        overlay.setOutputDir(cfg.outputDir);
        overlay.setProfileName(cfg.activeProfile);
        saveConfigIni(cfgPath, cfg);
      });
      profilesMenu.addAction(a);
    }
  };
  rebuildProfilesMenu();
  menu.addMenu(&profilesMenu);

  QAction settings("Settings…", &menu);
  QObject::connect(&settings, &QAction::triggered, &app, [&]() {
    auto* dlg = new SettingsDialog(cfg, overlay.isPinned());
    dlg->setAttribute(Qt::WA_DeleteOnClose, true);
    dlg->setApplyHandler([&](const AppConfig& newCfg, bool pinnedOn) {
      cfg = newCfg;
      cfg.pinned = pinnedOn;
      saveConfigIni(cfgPath, cfg);

      overlay.setOutputDir(cfg.outputDir);
      overlay.setOverlaySize(QSize(cfg.width, cfg.height));
      overlay.setMarginPx(cfg.marginPx);
      overlay.setVisibleOpacity(cfg.opacity);
      overlay.setFadeMs(cfg.fadeMs);
      overlay.setOrganize(cfg.organize);
      overlay.setProfileName(cfg.activeProfile);
      overlay.setMonitorMode(cfg.monitor);
      overlay.setPinned(pinnedOn);

      organize.setChecked(cfg.organize);
      pin.setChecked(pinnedOn);
      rebuildProfilesMenu();
    });
    dlg->show();
  });
  menu.addAction(&settings);

  QAction saveClipboard("Save Clipboard Now", &menu);
  QObject::connect(&saveClipboard, &QAction::triggered, &app, [&]() {
    overlay.saveClipboardNow();
  });
  menu.addAction(&saveClipboard);

  QAction openOutput("Open Output Folder", &menu);
  QObject::connect(&openOutput, &QAction::triggered, &app, [&]() {
    QDesktopServices::openUrl(QUrl::fromLocalFile(cfg.outputDir));
  });
  menu.addAction(&openOutput);

  QAction openConfig("Open Config", &menu);
  QObject::connect(&openConfig, &QAction::triggered, &app, [&]() {
    QDesktopServices::openUrl(QUrl::fromLocalFile(cfgPath));
  });
  menu.addAction(&openConfig);

  menu.addSeparator();
  QAction quit("Quit", &menu);
  QObject::connect(&quit, &QAction::triggered, &app, &QApplication::quit);
  menu.addAction(&quit);
  tray.setContextMenu(&menu);
  tray.show();

  overlay.setContextMenu(&menu);

  X11HotkeyHold hotkey;
  if (forceVisible) {
    overlay.setHotkeyVisible(true);
    return app.exec();
  }

  QTimer poll;
  poll.setInterval(25);
  bool lastHeld = false;
  bool lastVDown = false;
  QObject::connect(&poll, &QTimer::timeout, &overlay, [&]() {
    if (!hotkey.isValid()) return;
    const bool held = hotkey.isHeld();

    if (!overlay.isPinned()) {
      if (held != lastHeld) {
        lastHeld = held;
        overlay.setHotkeyVisible(held);
        if (logHotkey) {
          fprintf(stderr, "hotkey held=%s => visible=%s\n",
                  held ? "true" : "false",
                  held ? "true" : "false");
          fflush(stderr);
        }
      }
    } else {
      lastHeld = held;
    }

    const bool vDown = hotkey.isVDown();
    if (held && vDown && !lastVDown) {
      overlay.saveClipboardNow();
    }
    lastVDown = vDown;
  });
  poll.start();

  return app.exec();
}

#include "main.moc"
