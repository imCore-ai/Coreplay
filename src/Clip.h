#pragma once
// A piece of a source clip: a movie file, or an image sequence (the path of one of its frames).
// in / out are seconds in the source; -1 = from its start / to its end.
// A block on the playlist shelf is one or more segments that play one after the other
// (Ctrl+B cuts a block at the playhead, Ctrl+M merges blocks).
#include <QList>
#include <QString>
#include <QVariant>

struct Segment {
    QString path;
    double in = -1;
    double out = -1;
    double fps = 0;    // image sequences: the rate in / out were set at (frame = seconds x fps)
    bool whole() const { return in < 0 && out < 0; }
    bool operator==(const Segment& o) const { return path == o.path && in == o.in && out == o.out; }

    QVariantMap toMap() const { return {{"p", path}, {"i", in}, {"o", out}, {"f", fps}}; }
    static Segment fromMap(const QVariantMap& m) {
        return {m.value("p").toString(), m.value("i", -1).toDouble(), m.value("o", -1).toDouble(), m.value("f", 0).toDouble()};
    }
};
using Segments = QList<Segment>;

inline QVariant segmentsToVariant(const Segments& s) {
    QVariantList l;
    for (const Segment& g : s) l << g.toMap();
    return l;
}
inline Segments segmentsFromVariant(const QVariant& v) {
    Segments s;
    for (const QVariant& x : v.toList()) s << Segment::fromMap(x.toMap());
    return s;
}
