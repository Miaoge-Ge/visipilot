#pragma once

#include <QDir>
#include <QFileInfo>

namespace visipilot::ide
{
inline QString projectRootFor(const QString& script)
{
  if (script.isEmpty()) return {};
  auto dir = QFileInfo(script).absoluteDir();
  do
  {
    if (dir.dirName().endsWith(".vpt", Qt::CaseInsensitive)) return dir.absolutePath();
  } while (dir.cdUp());
  return {};
}

inline bool insideProject(const QDir& root, const QFileInfo& file)
{
  const QString path = file.canonicalFilePath();
  if (path.isEmpty()) return false;
  const auto rel = QDir(root.canonicalPath()).relativeFilePath(path);
  return !QDir::isAbsolutePath(rel) && !rel.startsWith("../") && rel != "..";
}
}
