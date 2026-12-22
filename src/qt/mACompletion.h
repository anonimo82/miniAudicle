#pragma once
#include <functional>
#include <QString>

class QsciScintilla;
using OpenDefinition = std::function<void(const QString &, int, int)>;
void installCompletion(QsciScintilla *editor, std::function<QString()> path = {}, OpenDefinition open = {});
int writeCompletionIndex();
