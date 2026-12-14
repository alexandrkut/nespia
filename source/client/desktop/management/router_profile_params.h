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

#ifndef CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILE_PARAMS_H
#define CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILE_PARAMS_H

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QString>

#include "base/crypto/secure_string.h"

class CredentialConfig;

// What a profile turns into on its way to a host, and what the address book turns into on its way
// into a profile. Every function here is pure: it builds JSON out of JSON and of the records of
// the address book, sends nothing and stores nothing, which is what makes it testable without a
// router or a host.
//
// The passwords of the address book are read by the caller and handed in; nothing of them is
// part of any result - the SRP pair that goes out is all the router and the host ever see.
namespace RouterProfileParams {

// The users of a credentials profile in the shape add_user and replace_users take:
// [{name, group, salt(hex), verifier(hex), sessions, flags}]. An empty array is what a payload
// that holds no list of users gives; the caller treats that as an error.
QJsonArray usersOfProfile(const QJsonValue& payload);

// The profiles of |list| - the "profiles" array of the answer of profile_list - that carry
// |kind|, each as {id, name, version, payload}. An empty array is what an empty list or a list
// of other kinds gives, and it is what the dialogs read as "no profile to offer here", which
// leaves them in the mode they had before.
QJsonArray profilesOfKind(const QJsonValue& list, const QString& kind);

// The params of add_user for one user of a profile: the same shape, one record deep.
QJsonObject addUserParams(const QJsonObject& user);

// The params of apply_full_config for a host_config profile: the config as the router stores it,
// nothing kept back. The session stamps the author of the command into the params on its way out.
QJsonObject fullConfigParams(const QJsonValue& payload);

// The users of a credentials profile built out of records of the address book. The SRP pair of
// every record is computed from its password - the pair is all that leaves the caller. The users
// get every session and stay enabled, which is what the dialog that adds a user by hand offers by
// default.
QJsonArray usersFromRecords(const QList<CredentialConfig>& records);

// The users of a profile with the pair of |user_name| recomputed from |password|: how the password
// of one user of a profile is changed. The pair is rebuilt for the group the user already has, so
// the change is a change of password and nothing else; the rest of the list is left as it is.
// An empty array is what comes back when the profile holds no such user.
QJsonArray usersWithPassword(const QJsonArray& users, const QString& user_name,
                             const SecureString& password);

} // namespace RouterProfileParams

#endif // CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILE_PARAMS_H
