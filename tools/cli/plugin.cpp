// SPDX-License-Identifier: MIT
#include "plugin.hpp"

#include "plus/PluginStore.hpp"

#include <iostream>
#include <string>
#include <vector>

namespace mitcad::cli {

int plugin_command(const std::vector<std::string>& args) {
  if (args.size() < 2) {
    std::cerr << "mitcad-cli plugin install <plugin.zip|folder>\nmitcad-cli plugin list\n";
    return 2;
  }
  if (args[1] == "list") {
    QString error;
    const QVector<mitcad::PluginInfo> plugins = mitcad::loadPlugins(&error);
    if (!error.isEmpty()) {
      std::cerr << "mitcad-cli plugin: " << error.toStdString() << "\n";
      return 1;
    }
    for (const mitcad::PluginInfo& plugin : plugins) {
      std::cout << plugin.id.toStdString() << " " << plugin.version.toStdString() << " "
                << (plugin.enabled ? "enabled" : "disabled") << " " << plugin.name.toStdString() << "\n";
    }
    return 0;
  }
  if (args[1] == "install" && args.size() >= 3) {
    QString id;
    QString error;
    if (!mitcad::installPlugin(QString::fromStdString(args[2]), &id, &error)) {
      std::cerr << "mitcad-cli plugin: " << error.toStdString() << "\n";
      return 1;
    }
    std::cout << "installed " << id.toStdString() << "\n";
    return 0;
  }
  std::cerr << "mitcad-cli plugin install <plugin.zip|folder>\nmitcad-cli plugin list\n";
  return 2;
}

} // namespace mitcad::cli
