#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/bmem.h>
#include <util/config-file.h>

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QMetaObject>
#include <QPointer>
#include <QStandardPaths>
#include <QString>
#include <QWidget>

#include <cstring>

#include "clips-window.hpp"
#include "common.hpp"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("clips-manager", "en-US")

static QPointer<ClipsWindow> g_window;

static QString GetRecordingPath()
{
	QString result;

	config_t *cfg = obs_frontend_get_profile_config();
	if (cfg) {
		const char *mode = config_get_string(cfg, "Output", "Mode");
		const bool advanced = mode && strcmp(mode, "Advanced") == 0;
		const char *p = advanced ? config_get_string(cfg, "AdvOut", "RecFilePath")
					 : config_get_string(cfg, "SimpleOutput", "FilePath");
		if (p && *p)
			result = QString::fromUtf8(p);
	}
	if (result.isEmpty())
		result = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
	return result;
}

static void ShowDock()
{
	QWidget *main = static_cast<QWidget *>(obs_frontend_get_main_window());
	if (!main)
		return;

	QDockWidget *dock = main->findChild<QDockWidget *>(QStringLiteral("clips-manager-dock"));
	if (dock) {
		dock->show();
		dock->raise();
	} else if (g_window) { // запасной вариант, если док ещё не создан
		g_window->show();
		g_window->raise();
		g_window->activateWindow();
	}
}

static void on_frontend_event(enum obs_frontend_event event, void *)
{
	if (event != OBS_FRONTEND_EVENT_REPLAY_BUFFER_SAVED)
		return;

	char *last = obs_frontend_get_last_replay();
	if (!last)
		return;
	const QString path = QString::fromUtf8(last);
	bfree(last);

	QMetaObject::invokeMethod(qApp, [path]() {
		if (g_window)
			g_window->uploadReplay(path);
	}, Qt::QueuedConnection);
}

bool obs_module_load(void)
{
	// Виджет живёт внутри дока OBS — его можно закрепить/открепить
	// и включать через Вид → Доки.
	auto *content = new ClipsWindow(nullptr, Qt::Widget);
	g_window = content;
	content->setRootFolder(GetRecordingPath());

	obs_frontend_add_dock_by_id("clips-manager-dock", obs_module_text("Clips.DockTitle"), content);

	auto *action = static_cast<QAction *>(
		obs_frontend_add_tools_menu_qaction(obs_module_text("Clips.OpenButton")));
	if (action)
		QObject::connect(action, &QAction::triggered, [] { ShowDock(); });

	obs_frontend_add_event_callback(on_frontend_event, nullptr);
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(on_frontend_event, nullptr);
	g_window.clear();
}
