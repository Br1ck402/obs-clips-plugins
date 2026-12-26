#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMetaObject>
#include <QPainter>
#include <QProcess>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScreen>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("replay-saved-sound", "en-US")

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Plays a custom sound and shows a popup when the replay buffer is saved";
}

/* ---------------- Настройки ---------------- */

struct Settings {
	std::string path;
	int volume = 80;          // 0..100
	bool onReplay = true;     // реакция на сохранение повтора
	bool onRecording = false; // реакция на остановку записи

	bool showToast = true;    // всплывающее уведомление
	int toastSeconds = 4;     // 1..10
	int toastCorner = 3;      // 0=верх-лево 1=верх-право 2=низ-лево 3=низ-право
};

static Settings g_settings;

static std::string settings_file()
{
	char *p = obs_module_config_path("settings.json");
	std::string s = p ? p : "";
	bfree(p);
	return s;
}

static void load_settings()
{
	std::string f = settings_file();
	obs_data_t *d = obs_data_create_from_json_file(f.c_str());
	if (!d)
		return;

	obs_data_set_default_int(d, "volume", 80);
	obs_data_set_default_bool(d, "onReplay", true);
	obs_data_set_default_bool(d, "onRecording", false);
	obs_data_set_default_bool(d, "showToast", true);
	obs_data_set_default_int(d, "toastSeconds", 4);
	obs_data_set_default_int(d, "toastCorner", 3);

	g_settings.path = obs_data_get_string(d, "path");
	g_settings.volume = std::clamp((int)obs_data_get_int(d, "volume"), 0, 100);
	g_settings.onReplay = obs_data_get_bool(d, "onReplay");
	g_settings.onRecording = obs_data_get_bool(d, "onRecording");
	g_settings.showToast = obs_data_get_bool(d, "showToast");
	g_settings.toastSeconds = std::clamp((int)obs_data_get_int(d, "toastSeconds"), 1, 10);
	g_settings.toastCorner = std::clamp((int)obs_data_get_int(d, "toastCorner"), 0, 3);
	obs_data_release(d);
}

static void save_settings()
{
	char *dir = obs_module_config_path("");
	if (dir) {
		os_mkdirs(dir);
		bfree(dir);
	}
	obs_data_t *d = obs_data_create();
	obs_data_set_string(d, "path", g_settings.path.c_str());
	obs_data_set_int(d, "volume", g_settings.volume);
	obs_data_set_bool(d, "onReplay", g_settings.onReplay);
	obs_data_set_bool(d, "onRecording", g_settings.onRecording);
	obs_data_set_bool(d, "showToast", g_settings.showToast);
	obs_data_set_int(d, "toastSeconds", g_settings.toastSeconds);
	obs_data_set_int(d, "toastCorner", g_settings.toastCorner);

	std::string f = settings_file();
	obs_data_save_json_safe(d, f.c_str(), "tmp", "bak");
	obs_data_release(d);
}

/* ---------------- Всплывающее уведомление ---------------- */

class Toast : public QWidget {
	QString m_title;
	QString m_text;
	QTimer m_timer;
	QPropertyAnimation *m_anim;

public:
	Toast()
		: QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint |
					   Qt::WindowStaysOnTopHint |
					   Qt::WindowDoesNotAcceptFocus |
					   Qt::WindowTransparentForInput |
					   Qt::NoDropShadowWindowHint)
	{
		setAttribute(Qt::WA_TranslucentBackground);
		setAttribute(Qt::WA_ShowWithoutActivating);
		setFixedSize(360, 78);
		setWindowOpacity(0.0);

		m_anim = new QPropertyAnimation(this, "windowOpacity", this);

		m_timer.setSingleShot(true);
		QObject::connect(&m_timer, &QTimer::timeout, this,
				 [this]() { fadeTo(0.0, 400); });

		QObject::connect(m_anim, &QPropertyAnimation::finished, this,
				 [this]() {
					 if (windowOpacity() < 0.01)
						 hide();
				 });
	}

	void showMessage(const QString &title, const QString &text,
			 int seconds, int corner, QWidget *refWindow)
	{
		m_title = title;
		m_text = text;
		update();

		// Позиция
		QScreen *scr = refWindow ? refWindow->screen() : nullptr;
		if (!scr)
			scr = QGuiApplication::primaryScreen();
		if (!scr) {
			hide();
			return;
		}
		QRect g = scr->availableGeometry();
		const int margin = 24;

		bool left = (corner == 0 || corner == 2);
		bool top = (corner == 0 || corner == 1);
		int x = left ? g.left() + margin
			     : g.right() - width() - margin + 1;
		int y = top ? g.top() + margin
			    : g.bottom() - height() - margin + 1;
		move(x, y);

		m_timer.stop();
		if (!isVisible()) {
			setWindowOpacity(0.0);
			show();
		}
		fadeTo(1.0, 200);
		m_timer.start(seconds * 1000);
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);

		QRectF r = rect().adjusted(1, 1, -1, -1);

		// Фон
		p.setPen(QPen(QColor(255, 255, 255, 30), 1));
		p.setBrush(QColor(28, 28, 32, 240));
		p.drawRoundedRect(r, 12, 12);

		// Зелёная полоса слева
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(60, 200, 110));
		p.drawRoundedRect(QRectF(r.left() + 10, r.top() + 12, 5,
					 r.height() - 24),
				  2.5, 2.5);

		// Иконка-галочка
		QFont iconFont = font();
		iconFont.setPointSize(20);
		iconFont.setBold(true);
		p.setFont(iconFont);
		p.setPen(QColor(60, 200, 110));
		p.drawText(QRect(24, 0, 40, height()), Qt::AlignCenter,
			   QString::fromUtf8("✔"));

		// Заголовок
		QFont tf = font();
		tf.setPointSize(11);
		tf.setBold(true);
		p.setFont(tf);
		p.setPen(Qt::white);
		p.drawText(QRect(72, 14, width() - 84, 24),
			   Qt::AlignLeft | Qt::AlignVCenter, m_title);

		// Текст (имя файла)
		QFont sf = font();
		sf.setPointSize(9);
		p.setFont(sf);
		p.setPen(QColor(190, 190, 200));
		QFontMetrics fm(sf);
		QString elided = fm.elidedText(m_text, Qt::ElideMiddle,
					       width() - 84);
		p.drawText(QRect(72, 40, width() - 84, 22),
			   Qt::AlignLeft | Qt::AlignVCenter, elided);
	}

private:
	void fadeTo(qreal value, int ms)
	{
		m_anim->stop();
		m_anim->setDuration(ms);
		m_anim->setStartValue(windowOpacity());
		m_anim->setEndValue(value);
		m_anim->start();
	}
};

static Toast *g_toast = nullptr;

static void show_toast(const QString &title, const QString &text)
{
	if (!g_settings.showToast)
		return;
	if (!g_toast)
		g_toast = new Toast();

	QWidget *main =
		static_cast<QWidget *>(obs_frontend_get_main_window());
	g_toast->showMessage(title, text, g_settings.toastSeconds,
			     g_settings.toastCorner, main);
}

/* ---------------- Воспроизведение ---------------- */

static void play_sound()
{
	if (g_settings.path.empty())
		return;

	QString path = QString::fromUtf8(g_settings.path.c_str());

#ifdef _WIN32
	// MCI умеет mp3, wav, wma и т.д.
	mciSendStringW(L"close rssnd", nullptr, 0, nullptr);

	std::wstring cmd = L"open \"" + path.toStdWString() + L"\" alias rssnd";
	if (mciSendStringW(cmd.c_str(), nullptr, 0, nullptr) != 0) {
		blog(LOG_WARNING, "[replay-saved-sound] cannot open sound file");
		return;
	}
	std::wstring vol = L"setaudio rssnd volume to " +
			   std::to_wstring(g_settings.volume * 10);
	mciSendStringW(vol.c_str(), nullptr, 0, nullptr);
	mciSendStringW(L"play rssnd from 0", nullptr, 0, nullptr);
#elif defined(__APPLE__)
	QProcess::startDetached(
		"afplay", {"-v", QString::number(g_settings.volume / 100.0), path});
#else
	int v = g_settings.volume * 65536 / 100;
	QProcess::startDetached("paplay",
				{"--volume=" + QString::number(v), path});
#endif
}

/* ---------------- События OBS ---------------- */

static void handle_replay_saved()
{
	if (!g_settings.onReplay)
		return;

	QString name;
	char *last = obs_frontend_get_last_replay();
	if (last) {
		name = QFileInfo(QString::fromUtf8(last)).fileName();
		bfree(last);
	}
	if (name.isEmpty())
		name = QString::fromUtf8("Файл успешно записан");

	play_sound();
	show_toast(QString::fromUtf8("Повтор сохранён"), name);
}

static void handle_recording_stopped()
{
	if (!g_settings.onRecording)
		return;

	play_sound();
	show_toast(QString::fromUtf8("Запись сохранена"),
		   QString::fromUtf8("Запись остановлена и записана на диск"));
}

static void on_frontend_event(enum obs_frontend_event event, void *)
{
	// Все действия с UI выполняем в главном потоке Qt
	switch (event) {
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_SAVED:
		QMetaObject::invokeMethod(qApp, []() { handle_replay_saved(); },
					  Qt::QueuedConnection);
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
		QMetaObject::invokeMethod(
			qApp, []() { handle_recording_stopped(); },
			Qt::QueuedConnection);
		break;
	default:
		break;
	}
}

/* ---------------- Окно настроек ---------------- */

static void show_settings_dialog()
{
	QWidget *parent = static_cast<QWidget *>(obs_frontend_get_main_window());

	QDialog dlg(parent);
	dlg.setWindowTitle("Replay Saved Sound");
	dlg.setMinimumWidth(480);

	auto *root = new QVBoxLayout(&dlg);

	// Файл
	root->addWidget(new QLabel("Звуковой файл (mp3, wav, ...):"));
	auto *row = new QHBoxLayout();
	auto *edit = new QLineEdit(QString::fromUtf8(g_settings.path.c_str()));
	auto *browse = new QPushButton("Обзор...");
	row->addWidget(edit);
	row->addWidget(browse);
	root->addLayout(row);

	// Громкость
	auto *volLabel = new QLabel(QString("Громкость: %1%").arg(g_settings.volume));
	auto *slider = new QSlider(Qt::Horizontal);
	slider->setRange(0, 100);
	slider->setValue(g_settings.volume);
	root->addWidget(volLabel);
	root->addWidget(slider);

	// Когда реагировать
	auto *cbReplay = new QCheckBox("Реагировать на сохранение повтора (Replay Buffer)");
	cbReplay->setChecked(g_settings.onReplay);
	auto *cbRec = new QCheckBox("Реагировать на остановку обычной записи");
	cbRec->setChecked(g_settings.onRecording);
	root->addWidget(cbReplay);
	root->addWidget(cbRec);

	// Уведомление
	auto *cbToast = new QCheckBox("Показывать всплывающее уведомление");
	cbToast->setChecked(g_settings.showToast);
	root->addWidget(cbToast);

	auto *toastRow = new QHBoxLayout();
	toastRow->addWidget(new QLabel("Время показа:"));
	auto *spin = new QSpinBox();
	spin->setRange(1, 10);
	spin->setSuffix(" сек");
	spin->setValue(g_settings.toastSeconds);
	toastRow->addWidget(spin);
	toastRow->addSpacing(16);
	toastRow->addWidget(new QLabel("Позиция:"));
	auto *combo = new QComboBox();
	combo->addItem("Верх слева");
	combo->addItem("Верх справа");
	combo->addItem("Низ слева");
	combo->addItem("Низ справа");
	combo->setCurrentIndex(g_settings.toastCorner);
	toastRow->addWidget(combo);
	toastRow->addStretch();
	root->addLayout(toastRow);

	auto updateToastEnabled = [=]() {
		spin->setEnabled(cbToast->isChecked());
		combo->setEnabled(cbToast->isChecked());
	};
	updateToastEnabled();
	QObject::connect(cbToast, &QCheckBox::toggled, &dlg,
			 [=](bool) { updateToastEnabled(); });

	// Кнопки
	auto *btns = new QHBoxLayout();
	auto *test = new QPushButton("Тест");
	auto *ok = new QPushButton("Сохранить");
	auto *cancel = new QPushButton("Отмена");
	btns->addWidget(test);
	btns->addStretch();
	btns->addWidget(ok);
	btns->addWidget(cancel);
	root->addLayout(btns);

	QObject::connect(browse, &QPushButton::clicked, &dlg, [&]() {
		QString f = QFileDialog::getOpenFileName(
			&dlg, "Выберите звук", edit->text(),
			"Аудио (*.mp3 *.wav *.wma *.ogg *.flac *.m4a *.aac);;Все файлы (*.*)");
		if (!f.isEmpty())
			edit->setText(f);
	});

	QObject::connect(slider, &QSlider::valueChanged, &dlg, [&](int v) {
		volLabel->setText(QString("Громкость: %1%").arg(v));
	});

	auto apply = [&]() {
		g_settings.path = edit->text().toUtf8().constData();
		g_settings.volume = slider->value();
		g_settings.onReplay = cbReplay->isChecked();
		g_settings.onRecording = cbRec->isChecked();
		g_settings.showToast = cbToast->isChecked();
		g_settings.toastSeconds = spin->value();
		g_settings.toastCorner = combo->currentIndex();
	};

	QObject::connect(test, &QPushButton::clicked, &dlg, [&]() {
		// «Тест» не должен менять сохранённые настройки: применяем временно
		const Settings saved = g_settings;
		apply();
		play_sound();
		show_toast(QString::fromUtf8("Повтор сохранён"),
			   QString::fromUtf8("Replay_2025-01-01_12-00-00.mp4"));
		g_settings = saved;
	});
	QObject::connect(ok, &QPushButton::clicked, &dlg, [&]() {
		apply();
		save_settings();
		dlg.accept();
	});
	QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);

	dlg.exec();
}

/* ---------------- Вход/выход модуля ---------------- */

bool obs_module_load(void)
{
	load_settings();

	QAction *action = static_cast<QAction *>(
		obs_frontend_add_tools_menu_qaction("Replay Saved Sound"));
	if (action)
		QObject::connect(action, &QAction::triggered, []() { show_settings_dialog(); });

	obs_frontend_add_event_callback(on_frontend_event, nullptr);
	blog(LOG_INFO, "[replay-saved-sound] loaded");
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(on_frontend_event, nullptr);

	delete g_toast;
	g_toast = nullptr;

#ifdef _WIN32
	mciSendStringW(L"close rssnd", nullptr, 0, nullptr);
#endif
}