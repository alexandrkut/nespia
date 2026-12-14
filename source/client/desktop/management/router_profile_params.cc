//
// Aspia Project
// Copyright (C) 2016-2026 Dmitry Chapyshev <dmitry@aspia.ru>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
//

#include "client/desktop/management/router_profile_params.h"

#include <QJsonDocument>

#include <optional>

#include "base/crypto/big_num.h"
#include "base/crypto/random.h"
#include "base/crypto/srp_math.h"
#include "base/peer/router_user.h"
#include "base/peer/user.h"
#include "client/config.h"
#include "proto/peer.h"

namespace RouterProfileParams {

namespace {

// The size of the SRP salt in bytes, the one the host asks for.
constexpr int kSaltSize = 64;

//--------------------------------------------------------------------------------------------------
// The pair of |password| for |name| in the group |group|. The same rule User::create follows,
// with the group the user already has instead of the default one: the verifier belongs to the
// parameters of its group, so a password change must not move the user to another group.
User makePair(const QString& name, const QString& group, const SecureString& password)
{
    const std::optional<SrpMath::NgPair> ng = SrpMath::pairByGroup(group);
    if (!ng.has_value())
        return User();

    User user;
    user.name = name;
    user.group = group;
    user.salt = Random::byteArray(kSaltSize);

    const BigNum s = BigNum::fromByteArray(user.salt);
    const BigNum N = BigNum::fromStdString(ng->first);
    const BigNum g = BigNum::fromStdString(ng->second);
    user.verifier = SrpMath::calc_v(name, password, s, N, g).toByteArray();

    return user;
}

} // namespace

//--------------------------------------------------------------------------------------------------
QJsonArray usersOfProfile(const QJsonValue& payload)
{
    if (!payload.isArray())
        return QJsonArray();

    const QJsonArray array = payload.toArray();

    for (const QJsonValue& value : array)
    {
        if (!value.isObject())
            return QJsonArray();
    }

    return array;
}

//--------------------------------------------------------------------------------------------------
QJsonArray profilesOfKind(const QJsonValue& list, const QString& kind)
{
    QJsonArray result;

    if (!list.isArray())
        return result;

    for (const QJsonValue& value : list.toArray())
    {
        if (!value.isObject())
            continue;

        const QJsonObject profile = value.toObject();
        if (profile.value("kind").toString() != kind)
            continue;

        QJsonObject entry;
        entry.insert("id", profile.value("id"));
        entry.insert("name", profile.value("name"));
        entry.insert("version", profile.value("version"));

        // The router stores the payload as a string of JSON; the dialogs want the value itself,
        // so a payload that parses is handed on parsed and one that does not stays a string.
        QJsonValue payload = profile.value("payload");
        if (payload.isString())
        {
            const QJsonDocument doc = QJsonDocument::fromJson(payload.toString().toUtf8());
            if (!doc.isNull())
                payload = doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(doc.object());
        }
        entry.insert("payload", payload);

        result.append(entry);
    }

    return result;
}

//--------------------------------------------------------------------------------------------------
QJsonObject addUserParams(const QJsonObject& user)
{
    // The record of a profile is already the shape add_user takes - the router checked it when the
    // profile was made. The six fields are copied one by one so that anything else a payload ever
    // grows stays out of the command.
    QJsonObject params;
    params.insert("name", user.value("name"));
    params.insert("group", user.value("group"));
    params.insert("salt", user.value("salt"));
    params.insert("verifier", user.value("verifier"));
    params.insert("sessions", user.value("sessions"));
    params.insert("flags", user.value("flags"));
    return params;
}

//--------------------------------------------------------------------------------------------------
QJsonObject fullConfigParams(const QJsonValue& payload)
{
    QJsonObject params;

    if (payload.isString())
    {
        params.insert("config_json", payload.toString());
    }
    else if (payload.isObject())
    {
        params.insert("config_json",
                      QString::fromUtf8(QJsonDocument(payload.toObject())
                                            .toJson(QJsonDocument::Compact)));
    }
    else
    {
        // Nothing a host could apply.
        return QJsonObject();
    }

    // Nothing is kept back: everything the profile carries is written and the rest of the host is
    // left as it is.
    params.insert("keep_local", QJsonArray());
    params.insert("dry_run", false);
    return params;
}

//--------------------------------------------------------------------------------------------------
QJsonArray usersFromRecords(const QList<CredentialConfig>& records)
{
    QJsonArray array;

    for (const CredentialConfig& record : records)
    {
        // A record without a password has no pair to compute, and a host user with an empty
        // password is refused by the host anyway: one such record makes the whole export fail
        // rather than quietly leave a user out of the profile.
        const RouterUser user = RouterUser::create(record.username(), record.password());
        if (!user.isValid())
            return QJsonArray();

        QJsonObject entry;
        entry.insert("name", user.name);
        entry.insert("group", user.group);
        entry.insert("salt", QString::fromLatin1(user.salt.toHex()));
        entry.insert("verifier", QString::fromLatin1(user.verifier.toHex()));
        entry.insert("sessions", static_cast<qint64>(proto::peer::SESSION_TYPE_ALL));
        entry.insert("flags", static_cast<qint64>(User::ENABLED));

        array.append(entry);
    }

    return array;
}

//--------------------------------------------------------------------------------------------------
QJsonArray usersWithPassword(const QJsonArray& users, const QString& user_name,
                             const SecureString& password)
{
    QJsonArray result;
    bool found = false;

    for (const QJsonValue& value : users)
    {
        if (!value.isObject())
            return QJsonArray();

        QJsonObject entry = value.toObject();

        if (entry.value("name").toString().compare(user_name, Qt::CaseInsensitive) == 0)
        {
            const User user = makePair(user_name, entry.value("group").toString(), password);
            if (!user.isValid())
                return QJsonArray();

            entry.insert("salt", QString::fromLatin1(user.salt.toHex()));
            entry.insert("verifier", QString::fromLatin1(user.verifier.toHex()));
            found = true;
        }

        result.append(entry);
    }

    // A profile that holds no such user has nothing to change, and an empty answer tells the
    // caller so instead of writing back a list that looks unchanged.
    return found ? result : QJsonArray();
}

} // namespace RouterProfileParams
