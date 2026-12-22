// SPDX-License-Identifier: GPL-2.0-or-later
#include "mACompletion.h"
#include "mACompletionContext.h"
#include "chuck.h"
#include "chuck_compile.h"
#include "chuck_type.h"
#include "chuck_errmsg.h"
#include <QToolTip>
#include <QFileSystemWatcher>
#include "util_string.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QRegularExpression>
#include <QFile>
#include <QPointer>
#include <QDateTime>
#include "mAPreferencesWindow.h"
#include "ZSettings.h"
#include <Qsci/qsciscintilla.h>
#include <QCoreApplication>
#include <QDir>
#include <QProcess>
#include <QMenu>
#include <QTimer>
#include <QCache>

static bool identifier(const QString &name)
{
    static const QRegularExpression pattern("^[A-Za-z_][A-Za-z_0-9]*$");
    return pattern.match(name).hasMatch();
}

static QJsonObject describe(Chuck_Type *type)
{
    QJsonObject instance, shared, docs, fields;
    if(type->nspc)
    {
        std::vector<Chuck_Func *> functions;
        type->nspc->get_funcs(functions);
        for(auto f : functions)
        {
            QString name = QString::fromStdString(f->base_name);
            if(!identifier(name)) continue;
            auto &members = f->is_static ? shared : instance;
            auto tips = members.value(name).toArray();
            QString tip = QString::fromStdString(f->signature(false));
            if(!f->doc.empty()) docs.insert(name, QString::fromStdString(f->doc));
            if(!tips.contains(tip)) tips.append(tip);
            members.insert(name, tips);
        }
        std::vector<Chuck_Value *> values;
        type->nspc->get_values(values);
        for(auto v : values)
        {
            QString name = QString::fromStdString(v->name);
            if(!v->func_ref && identifier(name))
            {
                (v->is_static ? shared : instance).insert(name, QJsonArray());
                if(v->type) fields.insert(name, QString::fromStdString(v->type->name()));
                if(!v->doc.empty()) docs.insert(name, QString::fromStdString(v->doc));
            }
        }
    }
    QString parent;
    if(type->parent_type) parent = QString::fromStdString(type->parent_type->base_name);
    return {{"instance", instance}, {"static", shared}, {"parent", parent},
            {"docs", docs}, {"fields", fields}, {"doc", QString::fromStdString(type->doc)}};
}

// Runs in a short-lived child. Compile only for diagnostics, never start the VM.
int writeCompletionIndex()
{
    QFile input;
    input.open(stdin, QIODevice::ReadOnly);
    auto request = QJsonDocument::fromJson(input.readAll()).object();
    std::list<std::string> modules, system;
    for(auto path : request["modules"].toArray())
        modules.push_back(path.toString().toStdString());
    if(request["system"].toBool())
    {
        const char *paths = getenv(g_envvar_path_system);
        parse_path_list(paths ? paths : g_default_path_system, system);
    }
    ChucK chuck;
    chuck.setParam(CHUCK_PARAM_OTF_ENABLE, (t_CKINT)0);
    chuck.setParam(CHUCK_PARAM_CHUGIN_ENABLE, (t_CKINT)!system.empty());
    chuck.setParam(CHUCK_PARAM_IMPORT_PATH_SYSTEM, system);
    chuck.setParam(CHUCK_PARAM_USER_CHUGINS, modules);
    if(!chuck.init()) return 1;

    if(request.contains("check"))
    {
        auto source = request.value("check").toString();
        // Never allow the compiler to resolve native imports from a document.
        if(source.contains("@import")) return 2;
        QJsonObject diagnostic;
        if(!chuck.compiler()->compileCode(source.toStdString()))
        {
            diagnostic.insert("message", QString::fromUtf8(EM_lasterror()));
            diagnostic.insert("line", int(EM_lineNum));
        }
        auto data = QJsonDocument(diagnostic).toJson(QJsonDocument::Compact);
        fprintf(stdout, "\nMA-CHECK %s\n", data.constData());
        return 0;
    }
    auto env = chuck.compiler()->env();
    QJsonObject index;
    for(auto space : {env->global(), env->user()})
    {
        if(!space) continue;
        std::vector<Chuck_Type *> types;
        space->get_types(types);
        for(auto type : types)
        {
            QString name = QString::fromStdString(type->base_name);
            if(identifier(name)) index.insert(name, describe(type));
        }
    }
    auto data = QJsonDocument(index).toJson(QJsonDocument::Compact);
    fprintf(stdout, "\nMA-INDEX %s\n", data.constData());
    fflush(stdout);
    return 0;
}

namespace {
using Editor = QsciScintilla;

// Consume comments and literals as whole tokens so that examples in strings
// neither load libraries nor introduce apparent variable declarations.
QString codeOnly(QString text, QStringList *imports = nullptr)
{
    static const QRegularExpression tokens(R"ck(//[^\n]*|/\*[\s\S]*?(?:\*/|\z)|@import\s*"([^"\r\n]+)"|"(?:\\.|[^"\\])*"?|'(?:\\.|[^'\\])*'?)ck");
    auto matches = tokens.globalMatch(text);
    while(matches.hasNext())
    {
        auto m = matches.next();
        if(imports && m.capturedStart(1) >= 0) imports->append(m.captured(1));
        text.replace(m.capturedStart(), m.capturedLength(), QString(m.capturedLength(), ' '));
    }
    return text;
}

QByteArray requestFor(const QString &source, QStringList *directories = nullptr)
{
    ZSettings settings;
    bool enabled = settings.get(mAPreferencesEnableChuGins).toBool();
    QStringList modules, resolved;
    if(enabled)
    {
        QStringList imports;
        codeOnly(source, &imports);
        QStringList paths = settings.get(mAPreferencesChuGinPaths).toStringList();
        std::list<std::string> packages;
        const char *env = getenv(g_envvar_path_packages);
        parse_path_list(env ? env : g_default_path_packages, packages);
        for(auto &path : packages) paths.append(QString::fromStdString(path));

        // Imported native code must come from configured locations only.
        QStringList roots;
        for(auto path : paths)
        {
            if(path.isEmpty()) continue;
            QFileInfo info(QString::fromStdString(expand_filepath(path.toStdString())));
            if(info.isDir()) roots.append(info.canonicalFilePath());
            else if(info.isFile() && info.suffix() == "chug") modules.append(info.absoluteFilePath());
        }
        if(directories)
        {
            *directories = roots;
            std::list<std::string> system;
            const char *path = getenv(g_envvar_path_system);
            parse_path_list(path ? path : g_default_path_system, system);
            for(const auto &dir : system)
                if(!dir.empty()) directories->append(QString::fromStdString(expand_filepath(dir)));
        }
        for(auto name : imports)
        {
            QString original = name;
            if(!name.endsWith(".chug")) name += ".chug";
            for(const auto &root : roots)
            {
                QFileInfo file(QDir(root), name);
                auto path = file.canonicalFilePath();
                if(path.startsWith(root + "/") && file.isFile() && path.endsWith(".chug"))
                {
                    modules.append(path);
                    resolved.append(original);
                    break;
                }
            }
        }
    }
    modules.removeDuplicates();
    QJsonObject request{{"system", enabled}, {"modules", QJsonArray::fromStringList(modules)}};
    request.insert("resolved", QJsonArray::fromStringList(resolved));
    QJsonArray modified;
    for(const auto &module : modules)
        modified.append(QFileInfo(module).lastModified().toMSecsSinceEpoch());
    request.insert("modified", modified);
    return QJsonDocument(request).toJson(QJsonDocument::Compact);
}

class Completion : public QObject
{
    Editor *editor;
    QTimer debounce;
    QByteArray current;
    QJsonObject index;
    QPointer<QProcess> running;
    int pendingPosition = -1;

    void acceptIndex(const QJsonObject &result)
    {
        index = result;
        // A user may already be typing a member while a new import loads.
        if(editor->hasFocus() && pendingPosition == editor->SendScintilla(Editor::SCI_GETCURRENTPOS)
           && !editor->SendScintilla(Editor::SCI_AUTOCACTIVE))
            suggest(false);
        pendingPosition = -1;
    }

    void refresh()
    {
        auto key = requestFor(editor->text());
        if(key == current)
        {
            if(!running) pendingPosition = -1;
            return;
        }
        current = key;
        if(!watcher.files().isEmpty()) watcher.removePaths(watcher.files());
        for(auto path : QJsonDocument::fromJson(key).object().value("modules").toArray())
            watcher.addPath(path.toString());
        if(running)
        {
            running->kill();
            running = nullptr;
        }
        load(key);
    }

    void load(const QByteArray &key)
    {
        static QCache<QByteArray, QJsonObject> cache(16);
        if(auto cached = cache.object(key))
        {
            acceptIndex(*cached);
            return;
        }
        auto process = new QProcess(this);
        running = process;
        process->setStandardErrorFile(QProcess::nullDevice());
        connect(process, &QProcess::finished, this, [this, process, key](int code, QProcess::ExitStatus status) {
            process->deleteLater();
            if(running != process) return;
            running = nullptr;
            auto bytes = process->readAllStandardOutput();
            int pos = bytes.lastIndexOf("MA-INDEX ");

            auto result = QJsonDocument::fromJson(bytes.mid(pos + 9).split('\n').first()).object();
            if(status != QProcess::NormalExit || code != 0 || pos < 0 || result.isEmpty())
            {
                // A faulty native plugin must not take built-in completion down.
                if(key != "{}") load("{}");
                return;
            }
            cache.insert(key, new QJsonObject(result));
            acceptIndex(result);
        });
        QTimer::singleShot(15000, process, &QProcess::kill);
        process->start(QCoreApplication::applicationFilePath(), {"--completion-index"});
        process->write(key);
        process->closeWriteChannel();
    }

    std::function<QString()> filePath;
    QTimer checkTimer;
    QPointer<QProcess> checker;
    QFileSystemWatcher watcher;
    int indicator;
    int errorLine = -1;
    QString errorMessage;

    QDir directory() const
    {
        return filePath && !filePath().isEmpty() ? QFileInfo(filePath()).absoluteDir() : QDir::current();
    }

    CompletionContext context(int cursor) const
    {
        CompletionContext result(index);
        QStringList imports;
        auto code = codeOnly(editor->text(), &imports);
        auto root = directory().canonicalPath();
        for(auto name : imports)
        {
            if(!name.endsWith(".ck")) name += ".ck";
            QFileInfo info(directory(), name);
            // Read only ordinary local source files, never execute imported code.
            if(!info.isFile() || info.size() > 1024*1024 ||
               !info.canonicalFilePath().startsWith(root + "/")) continue;
            QFile file(info.canonicalFilePath());
            if(file.open(QIODevice::ReadOnly))
                result.parse(codeOnly(QString::fromUtf8(file.readAll())), 0, true);
        }
        result.parse(code, cursor);
        return result;
    }

    static QString receiver(const QString &prefix)
    {
        static const QRegularExpression chain(
            R"((\b\w+(?:\([^()\n]*\)|\[[^\]\n]*\])?(?:\s*\.\s*\w+(?:\([^()\n]*\)|\[[^\]\n]*\])?)*)\s*\.\s*$)");
        return chain.match(prefix).captured(1);
    }

    void inspect(int pos, bool jump, QPoint point = {})
    {
        if(pos < 0) return;
        int line, column;
        editor->lineIndexFromPosition(pos, &line, &column);
        if(!jump && line == errorLine)
        {
            QToolTip::showText(point, errorMessage.toHtmlEscaped(), editor);
            return;
        }
        int start = editor->SendScintilla(Editor::SCI_WORDSTARTPOSITION, pos, 1L);
        int end = editor->SendScintilla(Editor::SCI_WORDENDPOSITION, pos, 1L);
        QString name = editor->text(start, end);
        if(!identifier(name)) return;
        auto prefix = editor->text(0, start);
        auto symbols = context(prefix.size());
        auto expr = receiver(prefix.section('\n', -1));
        if(jump)
        {
            int offset = symbols.definition(expr, name);
            if(offset < 0) return;
            jumpTo(offset);
        }
        else
        {
            auto text = symbols.description(expr, name);
            if(!text.isEmpty()) QToolTip::showText(point, "<pre>"+text.toHtmlEscaped()+"</pre>", editor);
        }
    }

    void check()
    {
        if(!diagnostics || debounce.isActive()) return;
        auto source = editor->text();
        if(source.trimmed().isEmpty() || source.size() > 1024*1024) return;
        auto request = QJsonDocument::fromJson(current).object();
        auto resolved = request.value("resolved").toArray();
        // Keep source line numbers while removing imports already loaded by
        // the worker. Skip unsupported imports rather than reporting false errors.
        static const QRegularExpression directive(R"ck(@import[ \t]+"([^"\r\n]+)"[ \t]*;?)ck");
        auto matches = directive.globalMatch(source);
        while(matches.hasNext())
        {
            auto m = matches.next();
            if(!resolved.contains(m.captured(1))) return;
            source.replace(m.capturedStart(), m.capturedLength(), QString(m.capturedLength(), ' '));
        }
        if(source.contains("@import")) return;
        request.insert("check", source);
        auto process = new QProcess(this);
        checker = process;
        process->setStandardErrorFile(QProcess::nullDevice());
        connect(process, &QProcess::finished, this, [this, process](int code, QProcess::ExitStatus status) {
            process->deleteLater();
            if(process != checker || code || status != QProcess::NormalExit) return;
            auto bytes = process->readAllStandardOutput();
            int pos = bytes.lastIndexOf("MA-CHECK ");
            if(pos < 0) return;
            auto result = QJsonDocument::fromJson(bytes.mid(pos+9).split('\n').first()).object();
            auto message = result.value("message").toString();
            static const QRegularExpression location(R"(^<compiled.code>:(\d+):(\d+):\s*(.*))");
            auto m = location.match(message);
            if(!m.hasMatch()) return;
            int line = m.captured(1).toInt()-1;
            if(line < 0 || line >= editor->lines()) return;
            int start = editor->positionFromLineIndex(line, 0);
            int length = editor->SendScintilla(Editor::SCI_GETLINEENDPOSITION, line) - start;
            if(!length) return;
            int at = start + qBound(0, m.captured(2).toInt()-1, length-1);
            int end = editor->SendScintilla(Editor::SCI_WORDENDPOSITION, at, 1L);
            errorLine = line;
            errorMessage = m.captured(3);
            editor->SendScintilla(Editor::SCI_SETINDICATORCURRENT, indicator);
            editor->SendScintilla(Editor::SCI_INDICATORFILLRANGE, at, long(qMax(1, end-at)));
        });
        QTimer::singleShot(10000, process, &QProcess::kill);
        process->start(QCoreApplication::applicationFilePath(), {"--completion-index"});
        process->write(QJsonDocument(request).toJson(QJsonDocument::Compact));
        process->closeWriteChannel();
    }

    void changed()
    {
        pendingPosition = -1;
        if(checker)
        {
            checker->kill();
            checker = nullptr;
        }
        if(errorLine >= 0)
        {
            editor->SendScintilla(Editor::SCI_SETINDICATORCURRENT, indicator);
            editor->SendScintilla(Editor::SCI_INDICATORCLEARRANGE, 0UL, long(editor->length()));
            errorLine = -1;
            QToolTip::hideText();
        }
        debounce.start(300);
        checkTimer.start(850);
    }

    void showList(const QStringList &names, const QString &word)
    {
        QStringList choices;
        for(const auto &name : names)
            if(name.startsWith(word) && name != word) choices.append(name);
        choices.removeDuplicates();
        choices.sort();
        if(!choices.isEmpty())
            editor->SendScintilla(Editor::SCI_AUTOCSHOW, word.toUtf8().size(), choices.join(" ").toUtf8().constData());
    }

    void suggest(bool manual)
    {
        int pos = editor->SendScintilla(Editor::SCI_GETCURRENTPOS);
        int line = editor->SendScintilla(Editor::SCI_LINEFROMPOSITION, pos);
        auto before = editor->text(editor->positionFromLineIndex(line, 0), pos);
        static const QRegularExpression module(R"ck(^\s*@import\s+"([\w.-]*)$)ck");
        auto importing = module.match(before);
        if(importing.hasMatch())
        {
            callable.clear();
            QStringList names = directory().entryList({"*.ck"}, QDir::Files);
            QStringList paths;
            requestFor(QString(), &paths);
            for(const auto &path : paths)
                names.append(QDir(path).entryList({"*.chug"}, QDir::Files));
            names.removeIf([](const QString &name) {
                static const QRegularExpression safeName("^[a-zA-Z0-9._-]+$");
                return !safeName.match(name).hasMatch();
            });
            showList(names, importing.captured(1));
            return;
        }
        static const QRegularExpression token(R"((\w*)$)");
        bool call = before.endsWith('(') || before.endsWith(',');
        int arg = 0;
        if(call)
        {
            int open = before.lastIndexOf('(');
            if(open < 0) return;
            arg = before.mid(open).count(',');
            before.truncate(open);
        }
        QString word = token.match(before).captured(1);
        before.chop(word.size());
        if(!manual && !call && !word.isEmpty() && editor->SendScintilla(Editor::SCI_AUTOCACTIVE)) return;
        bool units = before.endsWith("::");
        if(!manual && !call && !units && !before.endsWith('.') && word.size() < 2) return;
        auto prefix = editor->text(0, pos);
        if(!prefix.isEmpty() && !codeOnly(prefix).endsWith(prefix.right(1))) return;
        if(units)
        {
            callable.clear();
            showList({"samp","ms","second","minute","hour","day","week"}, word);
            return;
        }
        QString expr = receiver(before);
        if(before.endsWith('.') && expr.isEmpty()) return;
        auto options = context(prefix.size()).options(expr);
        if(options.isEmpty() && !expr.isEmpty() && (debounce.isActive() || running))
            pendingPosition = pos;
        if(!call)
        {
            callable.clear();
            for(auto it = options.begin(); it != options.end(); ++it)
                if(!it.value().toArray().isEmpty()) callable.insert(it.key());
            showList(options.keys(), word);
            return;
        }
        QStringList tips;
        for(auto tip : options.value(word).toArray()) tips.append(tip.toString());
        if(tips.isEmpty()) return;
        auto text = tips.join("\n").toUtf8();
        editor->SendScintilla(Editor::SCI_CALLTIPSHOW, pos, text.constData());
        for(int start = text.indexOf('(')+1; start > 0; )
        {
            int close = text.indexOf(')', start);
            if(close < 0) break;
            auto args = text.mid(start, close-start).split(',');
            if(arg < args.size() && !args[arg].trimmed().isEmpty())
            {
                for(int i = 0; i < arg; ++i) start += args[i].size()+1;
                editor->SendScintilla(Editor::SCI_CALLTIPSETHLT, start, long(start+args[arg].size()));
                break;
            }
            start = text.indexOf('(', close)+1;
        }
    }

    bool diagnostics = true;
    bool parentheses = false;
    QSet<QString> callable;

    void jumpTo(int offset)
    {
        QString before = editor->text().left(offset);
        editor->setCursorPosition(before.count('\n'), before.section('\n', -1).size());
        editor->ensureCursorVisible();
        editor->setFocus();
    }

    void navigate(bool occurrences)
    {
        auto menu = new QMenu(editor);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        QString text = editor->text();
        QMap<int, QString> items;
        if(occurrences)
        {
            int line, column;
            editor->getCursorPosition(&line, &column);
            QString word = editor->wordAtLineIndex(line, column);
            if(identifier(word))
            {
                QRegularExpression token("\\b" + word + "\\b");
                auto matches = token.globalMatch(codeOnly(text));
                while(matches.hasNext())
                {
                    int offset = matches.next().capturedStart();
                    int start = offset ? text.lastIndexOf('\n', offset-1)+1 : 0;
                    items.insert(offset, text.mid(start, 100).section('\n',0,0).simplified());
                }
            }
        }
        else items = context(0).outline;
        int line = 1, last = 0;
        for(auto it = items.begin(); it != items.end(); ++it)
        {
            line += QStringView(text).mid(last, it.key()-last).count('\n');
            last = it.key();
            auto label = QString::number(line) + "   " + it.value();
            menu->addAction(label.replace("&","&&"), this, [this, last] { jumpTo(last); });
        }
        if(items.isEmpty()) menu->addAction("No matches")->setEnabled(false);
        menu->popup(editor->mapToGlobal(QPoint(32,32)));
    }

    void showError()
    {
        if(errorLine < 0) return;
        editor->setCursorPosition(errorLine, 0);
        editor->ensureCursorVisible();
        QToolTip::showText(editor->mapToGlobal(QPoint(32,32)), errorMessage, editor);
    }

    void setupActions()
    {
        QList<QAction *> actions;
        auto add = [&](QString label, QKeySequence key, auto callback) {
            auto action = new QAction(label, editor);
            action->setShortcut(key);
            action->setShortcutContext(Qt::WidgetShortcut);
            editor->addAction(action);
            connect(action, &QAction::triggered, this, callback);
            actions.append(action);
        };
        add("Complete", QKeySequence("Ctrl+Space"), [this] { suggest(true); });
        add("Go to Definition", Qt::Key_F12, [this] {
            inspect(editor->SendScintilla(Editor::SCI_GETCURRENTPOS), true);
        });
        add("Document Symbols", QKeySequence("Ctrl+Shift+O"), [this] { navigate(false); });
        add("Word Occurrences", QKeySequence("Shift+F12"), [this] { navigate(true); });
        add("Show Compiler Error", Qt::Key_F8, [this] { showError(); });
        editor->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(editor, &Editor::customContextMenuRequested, this, [this, actions](QPoint point) {
            auto menu = editor->createStandardContextMenu();
            menu->setAttribute(Qt::WA_DeleteOnClose);
            menu->addSeparator();
            menu->addActions(actions);
            auto settings = menu->addMenu("Code Assistance");
            auto checkAction = settings->addAction("Live Diagnostics");
            checkAction->setCheckable(true);
            checkAction->setChecked(diagnostics);
            connect(checkAction, &QAction::toggled, this, [this](bool on) { diagnostics = on; changed(); });
            auto pairs = settings->addAction("Insert Parentheses on Completion");
            pairs->setCheckable(true);
            pairs->setChecked(parentheses);
            connect(pairs, &QAction::toggled, this, [this](bool on) { parentheses = on; });
            auto snippets = menu->addMenu("Insert Snippet");
            snippets->setEnabled(!editor->isReadOnly());
            auto snippet = [this, snippets](QString name, QString body) {
                snippets->addAction(name, this, [this, body] {
                    editor->beginUndoAction();
                    editor->replaceSelectedText(body);
                    editor->endUndoAction();
                });
            };
            snippet("Oscillator", "SinOsc osc => dac;\n440 => osc.freq;\n0.1 => osc.gain;\n1::second => now;\n");
            snippet("Time loop", "while(true)\n{\n    10::ms => now;\n}\n");
            snippet("Function", "fun void play(float hz)\n{\n    SinOsc osc => dac;\n    hz => osc.freq;\n    100::ms => now;\n}\n");
            menu->popup(editor->viewport()->mapToGlobal(point));
        });
        connect(editor, &Editor::SCN_AUTOCCOMPLETED, this, [this](const char *name, int, int ch, int) {
            if(!parentheses || ch == '(' || !callable.contains(QString::fromUtf8(name))) return;
            int pos = editor->SendScintilla(Editor::SCI_GETCURRENTPOS);
            if(editor->SendScintilla(Editor::SCI_GETCHARAT, pos) == '(') return;
            editor->insert("()");
            editor->SendScintilla(Editor::SCI_GOTOPOS, pos+1);
            suggest(true);
        });
    }

public:
    Completion(Editor *edit, std::function<QString()> path) : QObject(edit), editor(edit), filePath(path)
    {
        indicator = edit->indicatorDefine(Editor::SquiggleIndicator);
        edit->setIndicatorForegroundColor(QColor("#de4141"), indicator);
        edit->SendScintilla(Editor::SCI_SETMOUSEDWELLTIME, 500);
        connect(edit, &Editor::SCN_DWELLSTART, this, [this](int pos, int x, int y) {
            inspect(pos, false, editor->viewport()->mapToGlobal(QPoint(x,y)));
        });
        connect(edit, &Editor::SCN_DWELLEND, this, [](int,int,int) { QToolTip::hideText(); });
        setupActions();
        checkTimer.setSingleShot(true);
        connect(&checkTimer, &QTimer::timeout, this, &Completion::check);
        connect(&watcher, &QFileSystemWatcher::fileChanged, this, [this] { current.clear(); changed(); });
        debounce.setSingleShot(true);
        connect(&debounce, &QTimer::timeout, this, &Completion::refresh);
        connect(editor, &Editor::textChanged, this, &Completion::changed);
        connect(editor, &Editor::SCN_CHARADDED, this, [this](int ch) {
            if(ch == ')' || ch == ';' || ch == '\n') editor->SendScintilla(Editor::SCI_CALLTIPCANCEL);
            if(ch == '"' || ch == ':' || ch == ',' || ch == '.' || ch == '(' || ch == '_' || QChar(ch).isLetterOrNumber()) suggest(false);
        });
        debounce.start(0);
        checkTimer.start(850);
    }
};
}

void installCompletion(QsciScintilla *editor, std::function<QString()> path)
{
    new Completion(editor, path);
}
