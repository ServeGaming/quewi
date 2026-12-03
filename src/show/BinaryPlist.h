#pragma once

// A reader for Apple binary property lists ("bplist00"), and for the
// NSKeyedArchiver object graphs that are stored in them (QLab workspaces).
//
// Both readers are written for files we don't control: every offset, count and
// length is bounds-checked, cycles and over-deep nesting are refused, and a bad
// file gives an error message, never a crash or a loop.

#include <QByteArray>
#include <QMetaType>
#include <QString>
#include <QVariant>

namespace quewi::show::bplist {

// A bplist object reference as a value (type 0x8n). NSKeyedArchiver uses these
// to point at entries of its "$objects" array.
struct Uid {
    quint64 value = 0;
    bool operator==(const Uid &o) const { return value == o.value; }
};

// Parses a whole bplist00 file into a QVariant tree:
//   null/fill -> invalid QVariant, bool -> bool, int -> qlonglong, real -> double,
//   date -> QDateTime (UTC), data -> QByteArray, strings -> QString,
//   UID -> Uid, array/set -> QVariantList, dict -> QVariantMap (keys as text).
// Returns an invalid QVariant and fills `error` when the file is malformed.
QVariant parse(const QByteArray &data, QString *error);

} // namespace quewi::show::bplist

Q_DECLARE_METATYPE(quewi::show::bplist::Uid)

namespace quewi::show::keyedarchive {

// Reads an NSKeyedArchiver archive (the bytes of a bplist) into plain values:
//   NSDictionary/NSMutableDictionary -> QVariantMap
//   NSArray/NSSet (and Mutable)      -> QVariantList
//   NSString/NSMutableString         -> QString
//   NSAttributedString               -> QString (its text)
//   NSData/NSMutableData             -> QByteArray
//   any other object                 -> QVariantMap with "$class" = class name
//                                       plus the object's own keys
//   "$null"                          -> invalid QVariant
// Shared references are decoded once; a reference back into an object that is
// still being decoded (a cycle) decodes as null.
QVariant unarchive(const QByteArray &bplistBytes, QString *error);

} // namespace quewi::show::keyedarchive
