#include "mACompletion.h"
#include "mAPreferencesWindow.h"
#include "ZSettings.h"
#include <QApplication>
#include <QMenu>
#include <QToolTip>
#include <Qsci/qsciscintilla.h>
#include <QtTest/QTest>
#include <QTemporaryDir>

int main(int argc, char **argv)
{
    if(argc == 2 && QByteArray(argv[1]) == "--completion-index") return writeCompletionIndex();
    QTemporaryDir home;
    if(!home.isValid()) return 1;
    qputenv("XDG_CONFIG_HOME", home.path().toUtf8());
    QApplication app(argc, argv);
    QString dir = app.arguments().value(1);
    ZSettings settings;
    settings.set(mAPreferencesEnableChuGins, !dir.isEmpty());
    settings.set(mAPreferencesChuGinPaths, QStringList{dir});
    QsciScintilla editor;
    QString destination;
    int targetLine = -1, targetColumn = -1;
    installCompletion(&editor, [&] { return home.filePath("main.ck"); },
                      [&](QString path, int line, int column) {
                          destination = path;
                          targetLine = line;
                          targetColumn = column;
                      });
    editor.show();
    editor.setFocus();
    auto type = [&](QString source, const char *keys) {
        editor.SendScintilla(editor.SCI_AUTOCCANCEL);
        editor.SendScintilla(editor.SCI_CALLTIPCANCEL);
        editor.setText(source);
        editor.SendScintilla(editor.SCI_DOCUMENTEND);
        QTest::qWait(source.contains("@import") || source.isEmpty() ? 850 : 80);
        QTest::keyClicks(&editor, keys);
    };
    auto check = [&](bool expected, bool tip = false) {
        bool active = editor.SendScintilla(tip ? editor.SCI_CALLTIPACTIVE : editor.SCI_AUTOCACTIVE);
        if(active != expected) qFatal("Unexpected popup state for %s", qPrintable(editor.text()));
    };
    type("", ""); QTest::keyClick(&editor, Qt::Key_Space, Qt::ControlModifier); check(true);
    type("", "SinO"); check(true);
    type("SinOsc osc => dac;\nosc", ".fr"); check(true);
    type("SinOsc osc; osc.freq", "("); check(true, true);
    type("Math", ".ra"); check(true);
    type("// Math", ".ra"); check(false);
    type("unknown", "."); check(false);
    type("fun void play(SinOsc voice) { voice", ".fr"); check(true);
    type("fun void play(SinOsc voice) {} voice", ".fr"); check(false);
    type("SinOsc osc; { Event osc; osc", ".fr"); check(false);
    type("SinOsc osc; { Event osc; } osc", ".fr"); check(true);
    type("new SinOsc @=> auto voice; voice", ".fr"); check(true);
    type("global SinOsc osc; osc", ".fr"); check(true);
    type("me", ".yi"); check(true);
    type("SinOsc bank[4]; bank[0]", ".fr"); check(true);
    type("fun SinOsc tone() { SinOsc s; return s; } tone()", ".fr"); check(true);
    const QString overloads =
        "fun Event pick(int n) { Event e; return e; } "
        "fun SinOsc pick(float n) { SinOsc s; return s; } "
        "fun Gain pick() { Gain g; return g; } ";
    type(overloads + "pick(1.5)", ".fr"); check(true);
    type(overloads + "pick(1)", ".sig"); check(true);
    type(overloads + "pick()", ".ga"); check(true);
    type(overloads + "float hz; pick(hz)", ".fr"); check(true);
    type(overloads + "pick(unknown)", ".sig"); check(false);
    type("class Factory { " + overloads + " } Factory f; f.pick(1.5)", ".fr"); check(true);
    type("fun float scale(float x, float y) { return x*y; } scale", "("); check(true, true);
    type("class Synth { SinOsc wave; fun void play() {} } Synth s; s", ".pl"); check(true);
    type("class Synth { SinOsc wave; } Synth s; s.wave", ".fr"); check(true);
    type("class Tone extends SinOsc {} Tone t; t", ".fr"); check(true);
    type("10", "::m"); check(true);
    type("SinOsc tone;\n", "to"); check(true);
    type("SinOsc tone;\ntone", "");
    QTest::keyClick(&editor, Qt::Key_F12);
    int line, col;
    editor.getCursorPosition(&line, &col);
    if(line != 0 || col != 7) qFatal("F12 went to %d,%d",line,col);
    QFile file(home.filePath("Lead.ck"));
    if(!file.open(QIODevice::WriteOnly)) return 1;
    file.write("public class Lead { fun void play() {} } class Hidden { fun void play() {} }");
    file.close();
    type("@import \"Lead.ck\"\nLead s; s", ".pl"); check(true);
    type("@import \"Lead.ck\"\nHidden s; s", ".pl"); check(false);
    type("@import \"", "Le"); check(true);
    auto save = [&](QString name, QByteArray code) {
        QFile module(home.filePath(name));
        if(!module.open(QIODevice::WriteOnly) || module.write(code) != code.size())
            qFatal("Could not save module");
    };
    save("Voice.ck", "@import \"Lead.ck\"\npublic class Voice extends Lead {}");
    type("@import \"Voice\"\nVoice v; v", ".pl"); check(true);
    type("@import \"Voice.ck\"\nVoice v; v.play", "");
    QTest::keyClick(&editor, Qt::Key_F12);
    if(destination != QFileInfo(file).canonicalFilePath() || targetLine != 0 || targetColumn != 29)
        qFatal("Wrong inherited definition: %s %d:%d", qPrintable(destination), targetLine, targetColumn);
    auto expectMark = [&](int pos) {
        if(!QTest::qWaitFor([&] { return editor.SendScintilla(editor.SCI_INDICATORALLONFOR, pos) != 0; }, 4000))
            qFatal("Missing import diagnostic: %s", qPrintable(editor.text()));
    };
    QString bad = "@import \"Voice.ck\"\nVoice v; v.unknown();";
    editor.setText(bad);
    expectMark(bad.indexOf("unknown"));
    editor.setText("@import \"Voice.ck\"\nVoice v; v.play();");
    QTest::qWait(1500);
    if(editor.SendScintilla(editor.SCI_INDICATORALLONFOR, 0)) qFatal("Valid import flagged");
    save("Lead.ck", "public class Lead { fun void play() { missing(); } }");
    expectMark(0);
    QTest::keyClick(&editor, Qt::Key_F8);
    if(!QToolTip::text().contains("Lead.ck")) qFatal("Lost dependency error location");
    save("Lead.ck", "@import \"Voice.ck\"\npublic class Lead { fun void play() {} }");
    type("@import \"Voice.ck\"\nVoice v; v", ".pl"); check(true);
    expectMark(0);
    QTest::keyClick(&editor, Qt::Key_F8);
    if(!QToolTip::text().contains("Circular import")) qFatal("Cycle not reported");
    editor.setText("// @import \"Voice.ck\"\nSinOsc x; x.missing();");
    expectMark(editor.text().indexOf("missing"));
    type("SinOsc x;\nx.unknown();", "");
    QTest::qWait(1400);
    if(!editor.SendScintilla(editor.SCI_INDICATORALLONFOR, 12)) qFatal("No diagnostic");
    QTest::keyClick(&editor, Qt::Key_F8);
    editor.getCursorPosition(&line, &col);
    if(line != 1 || col != 0) qFatal("F8 missed error");
    editor.setText("SinOsc x;\nx.freq(220);");
    QTest::qWait(1250);
    if(editor.SendScintilla(editor.SCI_INDICATORALLONFOR, 12)) qFatal("Stale diagnostic");
    if(!dir.isEmpty())
    {
        editor.setText("@import \"AudioIO\"\nAudioIO");
        editor.SendScintilla(editor.SCI_DOCUMENTEND);
        QTest::keyClicks(&editor, ".sa");
        if(!QTest::qWaitFor([&] { return editor.SendScintilla(editor.SCI_AUTOCACTIVE) != 0; }, 4000))
            qFatal("Completion did not refresh after import");
        type("@import \"AudioIO.chug\";\nAudioIO.channels", "("); check(true, true);
        type("// @import \"AudioIO\"\nAudioIO", ".sa"); check(false);
    }
    type("class Widget { fun void go() {} }\nWidget w; w.go();", "");
    auto popup = []() {
        auto menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if(!menu) qFatal("Expected an open menu");
        return menu;
    };
    qInfo("Testing outline");
    QTest::keyClick(&editor, Qt::Key_O, Qt::ControlModifier | Qt::ShiftModifier);
    if(popup()->actions().size() != 2) qFatal("Outline is incomplete");
    popup()->close();
    editor.activateWindow(); editor.setFocus();
    QTest::qWait(50);
    editor.setCursorPosition(1, 10);
    qInfo("Testing occurrences");
    QTest::keyClick(&editor, Qt::Key_F12, Qt::ShiftModifier);
    if(popup()->actions().size() != 2) qFatal("Occurrence count is wrong");
    popup()->close();
    editor.activateWindow(); editor.setFocus();
    QTest::qWait(50);
    editor.customContextMenuRequested(QPoint(10,10));
    auto menu = popup();
    bool enabled = false;
    for(auto action : menu->findChildren<QAction *>())
        if(action->text().startsWith("Insert Parentheses"))
        {
            action->trigger();
            enabled = true;
        }
    if(!enabled) qFatal("Parentheses action missing");
    menu->close();
    editor.activateWindow(); editor.setFocus();
    QTest::qWait(50);
    type("SinOsc osc; osc", ".fre");
    QTest::keyClick(&editor, Qt::Key_Tab);
    if(!editor.text().endsWith("osc.freq()")) qFatal("No parentheses: %s", qPrintable(editor.text()));
    check(true, true);
    editor.SCN_DWELLSTART(17, 8, 8);
    if(!QToolTip::text().contains("freq")) qFatal("Missing frequency documentation");
    qInfo("Completion checks passed");
}
