#pragma once
#include <functional>
#include <QString>

class QsciScintilla;
void installCompletion(QsciScintilla *editor, std::function<QString()> path = {});
int writeCompletionIndex();
