// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QMap>

// A tolerant outline for unfinished documents. Offsets are QString indices.
// Native API metadata and document classes use the same member representation.
class CompletionContext
{
    struct Scope {
        QString owner;
        bool classBody = false;
        QHash<QString, QString> variables;
        QHash<QString, int> locations;
    };
    QList<Scope> scopes;
    QHash<QString, QString> variables;
    QHash<QString, int> locations;
    QJsonObject functions;
    QHash<QString, QPair<QString,int>> external;
    QString owner;

    void declare(Scope &scope, QString name, QString type, int offset)
    {
        scope.variables.insert(name, type);
        scope.locations.insert(name, offset);
    }

    void addMember(QString type, QString name, QString result, bool shared, QString signature)
    {
        auto info = types.value(type).toObject();
        QString key = shared ? "static" : "instance";
        auto group = info.value(key).toObject();
        auto tips = group.value(name).toArray();
        if(!signature.isEmpty()) tips.append(signature);
        group.insert(name, tips);
        info.insert(key, group);
        auto fields = info.value("fields").toObject();
        fields.insert(name, result);
        info.insert("fields", fields);
        types.insert(type, info);
    }

public:
    QJsonObject types;
    QMap<int, QString> outline;
    explicit CompletionContext(const QJsonObject &api) : types(api) {}

    // Parse public classes from a local imported .ck file or the entire
    // current buffer. Only scopes containing the cursor contribute locals.
    void parse(const QString &code, int cursor, const QString &path = {})
    {
        bool imported = !path.isEmpty();
        static const QRegularExpression classes(
            R"(\b(public\s+)?class\s+(\w+)(?:\s+extends\s+(\w+))?[^;{}]*\{)");
        auto headers = classes.globalMatch(code);
        QHash<int, QString> bodies;
        while(headers.hasNext())
        {
            auto m = headers.next();
            if(imported && m.captured(1).isEmpty()) continue;
            QString name = m.captured(2);
            types.insert(name, QJsonObject{{"parent", m.captured(3).isEmpty() ? QString("Object") : m.captured(3)}});
            bodies.insert(m.capturedEnd()-1, name);
            if(imported) external.insert(name, {path, m.capturedStart(2)});
            else
            {
                locations.insert(name, m.capturedStart(2));
                outline.insert(m.capturedStart(2), "class " + name);
            }
        }
        static const QRegularExpression tokens(
            R"((\b(?:(?:public|private|protected|static)\s+)*(?:fun|function)\s+(?:static\s+)?)(\w+(?:\[\])*)\s+(\w+)\s*\(([^(){};]*)\)\s*\{|[{}]|\b(?:global\s+|public\s+|private\s+|protected\s+)?(static\s+)?(\w+)\s+@?\s*(\w+)(\s*\[[^;{}\]]*\])?)");
        static const QRegularExpression param(R"((\w+)\s+@?\s*(\w+)(\s*\[\])?)");
        scopes = {Scope()};
        scopes.first().variables = {{"me","Shred"}, {"adc","ADC"}, {"dac","DAC"}, {"blackhole","UGen"}};
        auto matches = tokens.globalMatch(code);
        bool captured = false;
        auto capture = [&] {
            for(const auto &scope : scopes)
            {
                variables.insert(scope.variables);
                locations.insert(scope.locations);
            }
            owner = scopes.last().owner;
            if(!owner.isEmpty()) variables.insert("this", owner);
            captured = true;
        };
        while(matches.hasNext())
        {
            auto m = matches.next();
            if(!imported && !captured && m.capturedStart() >= cursor) capture();
            auto &scope = scopes.last();
            if(m.captured() == "}")
            {
                if(scopes.size() > 1) scopes.removeLast();
            }
            else if(m.captured() == "{")
            {
                Scope next;
                next.classBody = bodies.contains(m.capturedStart());
                next.owner = bodies.value(m.capturedStart(), scope.owner);
                scopes.append(next);
            }
            else if(!m.captured(1).isEmpty())
            {
                QString name = m.captured(3);
                QString signature = m.captured(2) + " " + name + "(" + m.captured(4).simplified() + ")";
                if(scope.classBody)
                    addMember(scope.owner, name, m.captured(2), m.captured(1).contains("static"), signature);
                else if(!imported && scopes.size() == 1)
                {
                    auto tips = functions.value(name).toArray();
                    tips.append(signature);
                    functions.insert(name, tips);
                }
                if(imported && scope.classBody)
                    external.insert(scope.owner+"."+name, {path, m.capturedStart(3)});
                if(!imported)
                {
                    QString key = scope.owner.isEmpty() ? name : scope.owner+"."+name;
                    locations.insert(key, m.capturedStart(3));
                    outline.insert(m.capturedStart(3), key+"("+m.captured(4).simplified()+")");
                }
                Scope next;
                next.owner = scope.owner;
                auto params = param.globalMatch(m.captured(4));
                while(params.hasNext())
                {
                    auto p = params.next();
                    declare(next, p.captured(2), p.captured(1) + (p.captured(3).isEmpty() ? "" : "[]"),
                            m.capturedStart(4) + p.capturedStart(2));
                }
                scopes.append(next);
            }
            else if(types.contains(m.captured(6)))
            {
                QString type = m.captured(6);
                if(type == "auto")
                {
                    // Infer simple constructions, aliases and scalar literals.
                    static const QRegularExpression source(R"((\w+(?:\.\d+)?)(?:\([^()]*\))?\s*@?=>\s*$)");
                    int end = m.capturedStart();
                    auto value = source.match(code.mid(qMax(0,end-256), qMin(256,end))).captured(1);
                    if(types.contains(value)) type = value;
                    else if(!value.isEmpty() && value.front().isDigit()) type = value.contains('.') ? "float" : "int";
                    else for(auto it = scopes.crbegin(); it != scopes.crend(); ++it)
                    {
                        if(it->variables.contains(value))
                        {
                            type = it->variables.value(value);
                            break;
                        }
                    }
                }
                if(!m.captured(8).isEmpty() && !type.endsWith("[]")) type += "[]";
                QString name = m.captured(7);
                if(scope.classBody)
                {
                    addMember(scope.owner, name, type, !m.captured(5).isEmpty(), {});
                    if(imported) external.insert(scope.owner+"."+name, {path, m.capturedStart(7)});
                    else locations.insert(scope.owner+"."+name, m.capturedStart(7));
                }
                declare(scope, name, type, m.capturedStart(7));
            }
        }
        if(!imported && !captured) capture();
    }

    QJsonObject members(QString type, bool shared, QString group = {}) const
    {
        QJsonObject result;
        QSet<QString> seen;
        if(group.isEmpty()) group = shared ? "static" : "instance";
        while(types.contains(type) && !seen.contains(type))
        {
            seen.insert(type);
            auto info = types.value(type).toObject();
            auto entries = info.value(group).toObject();
            for(auto it = entries.begin(); it != entries.end(); ++it)
                if(it.key() != type && !result.contains(it.key())) result.insert(it.key(), it.value());
            type = info.value("parent").toString();
        }
        return result;
    }

    // Keep completion conservative when incomplete arguments could select
    // different return types. The compiler still makes the final decision.
    QString callType(const QJsonArray &tips, const QString &arguments) const
    {
        if(tips.size() == 1) return tips.first().toString().section(' ', 0, 0);
        static const QRegularExpression integer(R"(^[+-]?\d+$)");
        static const QRegularExpression decimal(R"(^[+-]?(?:\d+\.\d*|\.\d+)(?:[eE][+-]?\d+)?$)");
        static const QRegularExpression literal(R"ck("(?:\\.|[^"\\])*")ck");
        QString args = arguments.trimmed();
        args.replace(literal, "\"\"");
        QStringList actual;
        if(!args.isEmpty())
            for(auto arg : args.split(','))
            {
                arg = arg.trimmed();
                if(arg == "\"\"") actual.append("string");
                else if(integer.match(arg).hasMatch()) actual.append("int");
                else if(decimal.match(arg).hasMatch()) actual.append("float");
                else actual.append(variables.value(arg));
            }

        int best = -1;
        QSet<QString> results;
        for(auto tip : tips)
        {
            QString signature = tip.toString();
            QString params = signature.section('(',1).section(')',0,0).trimmed();
            auto formal = params.split(',', Qt::SkipEmptyParts);
            if(formal.size() != actual.size()) continue;
            int score = 0;
            for(int i = 0; i < actual.size(); ++i)
            {
                QString expected = formal[i].trimmed().section(' ',0,0);
                if(formal[i].contains("[]") && !expected.endsWith("[]")) expected += "[]";
                if(actual[i].isEmpty()) continue;
                if(actual[i] == expected) ++score;
                else if(actual[i] != "int" || expected != "float") { score = -1; break; }
            }
            if(score < 0 || score < best) continue;
            if(score > best) results.clear();
            best = score;
            results.insert(signature.section(' ',0,0));
        }
        return results.size() == 1 ? *results.begin() : QString();
    }

    QString resolve(const QString &expression, bool &shared) const
    {
        // Match whole calls so decimal points and quoted dots stay in arguments.
        static const QRegularExpression part(R"((\w+)(?:\(([^()]*)\)|(\[[^\]]*\]))?)");
        auto parts = part.globalMatch(expression);
        QString type;
        shared = false;
        bool first = true;
        while(parts.hasNext())
        {
            auto match = parts.next();
            QString name = match.captured(1);
            bool call = match.capturedStart(2) >= 0;
            bool indexed = match.capturedStart(3) >= 0;
            if(first)
            {
                first = false;
                shared = types.contains(name) && !variables.contains(name) && !call && !indexed;
                type = variables.value(name, name);
                if(call && functions.contains(name))
                    type = callType(functions.value(name).toArray(), match.captured(2));
            }
            else
            {
                auto tips = members(type, shared).value(name).toArray();
                type = tips.isEmpty() ? members(type, shared, "fields").value(name).toString()
                                      : callType(tips, match.captured(2));
                shared = false;
            }
            if(indexed && type.endsWith("[]")) type.chop(2);
        }
        return type;
    }

    QJsonObject options(const QString &expression) const
    {
        if(!expression.isEmpty())
        {
            bool shared;
            QString type = resolve(expression, shared);
            return members(type, shared);
        }
        auto result = functions;
        if(!owner.isEmpty())
        {
            auto local = members(owner, false);
            for(auto it = local.begin(); it != local.end(); ++it) result.insert(it.key(), it.value());
        }
        for(auto it = types.begin(); it != types.end(); ++it) result.insert(it.key(), QJsonArray());
        for(auto it = variables.begin(); it != variables.end(); ++it) result.insert(it.key(), QJsonArray());
        static const QStringList words = QString("fun class public private static extends if else for while until repeat return break continue new spork global true false null now dac adc blackhole me this").split(' ');
        for(auto &word : words) if(!result.contains(word)) result.insert(word, QJsonArray());
        return result;
    }

    QPair<QString,int> definition(const QString &expr, const QString &name) const
    {
        if(expr.isEmpty() && locations.contains(name)) return {{}, locations.value(name)};
        bool shared;
        QString type = expr.isEmpty() ? owner : resolve(expr, shared);
        QSet<QString> seen;
        while(!type.isEmpty() && !seen.contains(type))
        {
            seen.insert(type);
            QString key = type+"."+name;
            if(locations.contains(key)) return {{}, locations.value(key)};
            if(external.contains(key)) return external.value(key);
            type = types.value(type).toObject().value("parent").toString();
        }
        if(expr.isEmpty() && external.contains(name)) return external.value(name);
        return {{}, -1};
    }

    QString description(const QString &expr, const QString &name) const
    {
        if(expr.isEmpty() && variables.contains(name)) return variables.value(name)+" "+name;
        QStringList lines;
        for(auto tip : options(expr).value(name).toArray()) lines.append(tip.toString());
        bool shared;
        QString type = resolve(expr, shared);
        QString doc = expr.isEmpty() ? types.value(name).toObject().value("doc").toString()
                                     : members(type, shared, "docs").value(name).toString();
        if(!doc.isEmpty()) lines.append(doc);
        return lines.join("\n");
    }
};
