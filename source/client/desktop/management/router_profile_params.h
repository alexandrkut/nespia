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
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QHash>
#include <QList>
#include <QSet>
#include <QString>

#include "base/crypto/secure_string.h"
#include "client/router/router_types.h"

class CredentialConfig;

// What a profile turns into on its way to a host, and what the address book turns into on its way
// into a profile. Every function here is pure: it builds JSON out of JSON and of the records of
// the address book, sends nothing and stores nothing, which is what makes it testable without a
// router or a host.
//
// The passwords of the address book are read by the caller and handed in; nothing of them is
// part of any result - the SRP pair that goes out is all the router and the host ever see.
namespace RouterProfileParams {

// The mark the refusal set puts on a workspace id, so that a folder whose id happens to be
// equal to it - the ids of the two are counted in different tables, a workspace and a folder
// of it routinely come out with the same number - is not refused with it. Folder ids stay
// bare: only the workspace chain is read through this mark. The router's
// ProfileStorage::kNoDefaultsWorkspacePrefix is the same string: the two sets have to read
// each other's rules identically.
constexpr const char kNoDefaultsWorkspacePrefix[] = "workspace:";

// The users of a credentials profile in the shape add_user and replace_users take:
// [{name, group, salt(hex), verifier(hex), sessions, flags}]. An empty array is what a payload
// that holds no list of users gives; the caller treats that as an error.
QJsonArray usersOfProfile(const QJsonValue& payload);

// The profiles of a kind: see RouterProfileParams::profilesOf.
QJsonArray profilesOfKind(const QJsonValue& list, const QString& kind);

// Every profile of |list| - the "profiles" array of the answer of profile_list - each as
// {id, kind, name, version, updated_by, updated_at, payload}, with the payload handed on parsed
// rather than as the string of JSON the router stores it as. This is the full record the Host
// Profiles section works with; profilesOfKind above is the subset the bulk dialogs offer.
QJsonArray profilesOf(const QJsonValue& list);

// The assignments of the answer of profile_list - its "assignments" array - each as
// {profile_id, scope, scope_id, is_default} with the flag read as a boolean.
QJsonArray assignmentsOf(const QJsonObject& root);

// The rows of the application journal of the answer of profile_list - its "apply" array - each
// as {host_id, profile_id, version, state, last_attempt, detail}: what every host owes a profile
// and what became of it.
QJsonArray applyStatesOf(const QJsonObject& root);

// How one profile is attached to one place, for the tree of the Host Profiles section.
enum class AssignmentKind
{
    NONE,      // No row for this profile and place.
    SPACE,     // The profile is the default of this space (a folder).
    WORKSPACE, // The profile is the default of this workspace.
    HOST       // The profile is assigned to this host explicitly.
};

//--------------------------------------------------------------------------------------------------
// The names a place carries in one column of the assignments tree: for a folder or a workspace,
// the profiles of |kind| that are its default; for a host, the profiles of |kind| assigned to it
// explicitly, read out of |assignments| against the profiles of |profiles| (records of
// {id, kind, name}). A non-default assignment of a folder is not a name of the column - the
// resolution never takes it.
struct AssignmentNames
{
    QStringList assigned;
};

AssignmentNames assignmentNamesForPlace(const QJsonArray& assignments, const QJsonArray& profiles,
                                         const QString& scope, const QString& scope_id,
                                         const QString& kind);

//--------------------------------------------------------------------------------------------------
// Inheritance, the way the router resolves it (ProfileStorage::resolveAll) - the client side of
// it, so the columns of the assignments tree can show what a place actually takes instead of
// only the rows that name it.

// One profile that is in effect for a place, and where it comes from: assigned on the place
// itself, or taken over from the default of a folder or of a workspace above it.
struct EffectiveProfile
{
    QString profile_id;
    QString profile_name;
    bool own = false;     // Assigned on the place itself rather than inherited.
    QString source_scope; // "" when own, otherwise kScopeSpace or kScopeWorkspace.
    QString source_id;    // The id of that folder or workspace, "" when own.
};

// The profiles of |kind| in effect for the place (|scope|, |scope_id|), in the order the
// router builds them: the assignments of the place itself first, then the defaults of
// |space_chain| in the order given (nearest folder first), then the defaults of
// |workspace_chain| - every step in the ascending order of the profile id, a profile already
// taken not repeated, and a place named in |no_defaults| contributing no default. A non-default
// assignment of a folder or a workspace is not taken, the same way the resolution ignores it.
//
// |no_defaults| is the mirror of the decision the router's ProfileReconcile::noDefaultPlaces
// works out from the inheritance flags: the workspaces the host does not take defaults from,
// and the folders of those workspaces. Explicit assignments of the host are never refused by
// it. |assignments| is the list the tree shows - the loaded rows overlaid with the draft - so
// what comes back is what Apply would send, not only what the router holds today.
QList<EffectiveProfile> effectiveProfiles(const QJsonArray& assignments, const QJsonArray& profiles,
                                          const QString& scope, const QString& scope_id,
                                          const QStringList& space_chain,
                                          const QStringList& workspace_chain,
                                          const QString& kind,
                                          const QSet<QString>& no_defaults = {});

// The folders |host| sits in, nearest first and then their parents up to the root - the order
// the router's spaceChain walks them, the memberships in the order the router reported them.
// A host the router reported no membership for stands in no folder, so the chain is empty.
QStringList spaceChainForHost(const QList<RouterGroup>& groups, const RouterHost& host);

// The same chains over a folder-by-id map the caller built once: the tree rebuild reads the
// chains of every host and folder on every pass, and a parent looked up in the map instead of
// searched for in the list keeps that rebuild off the square of the folder count. The list
// overloads build the map and delegate, so the two can not drift.
QStringList spaceChainForFolder(const QHash<qint64, RouterGroup>& group_by_id, qint64 group_id);
QStringList spaceChainForHost(const QHash<qint64, RouterGroup>& group_by_id,
                              const RouterHost& host);

// The workspaces |host| belongs to in the order of its memberships, the root ones (group 0)
// included: the workspace of a host in no folder at all is the only chain that reaches it.
// A host with no membership gets an empty chain, the way the server's spaceChain does.
QStringList workspaceChainForHost(const RouterHost& host);

// The places whose defaults |host| does not take, as the ids the resolution compares against:
// the workspaces the host turned the inheritance off in (or whose folders did), and the
// folders of those workspaces above the cut - the client-side mirror of the decision the
// router's ProfileReconcile::noDefaultPlaces works out from the flags of the database. A
// workspace id in the set carries kNoDefaultsWorkspacePrefix, a folder id does not: the ids
// of the two tables are counted separately and a folder can carry the number of its
// workspace. A membership the host turned off refuses its workspace and its whole folder
// chain; every other state - auto, the legacy "enabled" which reads as the default
// inheritance now, and anything the record should never hold - is cut at the nearest
// disabled folder of its chain: that folder and the folders below it keep their defaults
// flowing, the folders over it and the workspace are refused. Handed to effectiveProfiles, it
// is what makes the columns of the tree show what the host would really get from Apply.
//
// |staged_host_flags| (workspace id -> state) and |staged_group_flags| (folder id -> state)
// are the flags the section has staged and the router does not hold yet: a staged flag of a
// place replaces the stored one of the same place, so the columns read what Apply will leave
// behind. Both default to nothing staged, which is the stored state alone.
QSet<QString> refusedDefaultPlaces(const QList<RouterGroup>& groups,
                                   const RouterHost& host,
                                   const QHash<qint64, qint64>& staged_host_flags = {},
                                   const QHash<qint64, qint64>& staged_group_flags = {});

// |group_id| and then its parents up to the root: the chain a folder resolves by - a folder
// takes what its hosts would, minus their explicit assignments, which the host column shows.
QStringList spaceChainForFolder(const QList<RouterGroup>& groups, qint64 group_id);

//--------------------------------------------------------------------------------------------------
// What is wrong with a new password typed twice, in the order the user dialog checks it: the
// two fields must match, the length must be the one a host accepts, and the password should
// meet the safety requirements (which the caller may still offer to keep). None: everything is
// in order.
enum class PasswordIssue
{
    NONE,
    MISMATCH,
    TOO_SHORT,
    TOO_LONG,
    UNSAFE
};

PasswordIssue checkPasswordPair(const SecureString& password, const SecureString& password_repeat);

// The kind of the assignment of |profile_id| to the place (scope, scope_id), NONE when there is
// no such row.
AssignmentKind assignmentKind(const QJsonArray& assignments, const QString& profile_id,
                              const QString& scope, const QString& scope_id);

// The params of profile_assign and of profile_unassign for one place.
QJsonObject assignParams(const QString& profile_id, const QString& scope,
                         const QString& scope_id, bool is_default);
QJsonObject unassignParams(const QString& profile_id, const QString& scope,
                           const QString& scope_id);

// The params of profile_modify built on the version the edit started from. A version the router
// has moved past answers a conflict and writes nothing, see profileErrorText below.
QJsonObject modifyParams(const QString& profile_id, qint64 base_version, const QString& name,
                         const QJsonValue& payload);

// A human-readable reading of a profile command error code, or an empty string when the caller
// is to show the code itself. The conflict is the one that has to be said in words: the edit was
// built on a version somebody else has already changed.
QString profileErrorText(const QString& error_code);

// The same, with the JSON answer of the command in hand: a uniqueness refusal carries the
// conflicting user (and profile) as structured fields, and the sentence is built - translated -
// here from them. An answer with no such fields is shown as the router wrote its "error" text,
// and the code is only the fallback for answers that carry no text either.
QString profileErrorText(const QString& error_code, const QString& result_json);

// The users of a profile built out of the answer of get_host_users - the snapshot of the users a
// host already has. Every user the host reports goes in with the pair it reported, disabled
// ones included and kept disabled, each in the shape add_user takes. An empty array is what a
// list that is not an array, holds no user, or holds a user without a pair gives - an old host
// that does not report the pair refuses the snapshot instead of silently leaving a user out.
QJsonArray usersFromHostUsers(const QJsonValue& host_users);

// The names the credentials profiles of |profiles| already hold, as a map from the lower-case
// user name to the name of the profile holding it - the early check of the add-user dialog,
// so a name taken by another profile is refused before anything is staged and sent. The
// profile of |exclude_profile_id| (the one being edited, empty when a new one is created) does
// not count against itself: its own users are the dialog's existing-names check. Profiles of
// other kinds hold no users and never appear. When two profiles hold the same name (data from
// before the uniqueness rule), the first in the list wins.
QHash<QString, QString> takenUserNames(const QJsonArray& profiles,
                                       const QString& exclude_profile_id);

// The name of the credentials profile in |profiles| (other than |exclude_profile_id|) that
// already holds a user named |user_name|, compared case-insensitively, or an empty string when
// no other profile holds it.
QString conflictingProfileNameForUser(const QJsonArray& profiles, const QString& user_name,
                                      const QString& exclude_profile_id);

// The name of the profile in |profiles| (other than |exclude_profile_id|) that already carries
// |profile_name|, compared case-insensitively and across every kind - a profile name is unique
// on the router whatever its kind, the way a user name is unique across the address book - or
// an empty string when no other profile holds it. The early check of the profile dialogs, so a
// name taken is refused before anything is staged and sent; the router answers
// kErrorAlreadyExists for the same name when the check did not run (a profile created elsewhere
// since). The profile of |exclude_profile_id| (the one being edited, empty when a new one is
// created) does not count against itself.
QString conflictingProfileNameForProfileName(const QJsonArray& profiles,
                                             const QString& profile_name,
                                             const QString& exclude_profile_id);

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

// The letters of a session mask: D for desktop, F for file transfer, I for system info, C for
// chat, T for terminal, joined by commas - the notation the host user list and the profile user
// list both show instead of the bare mask number. An empty mask gives an empty string.
QString sessionsToString(quint32 mask);

// The line of a user in a user list: the name, its session rights as letters in brackets when it
// has any - "alice (D,F,C)", or plain "alice" for a user with no session at all - and
// " (disabled)" for an account whose ENABLED flag is off.
QString userListLabel(const QJsonObject& user);

// The users of a profile with the pair of |user_name| recomputed from |password|: how the password
// of one user of a profile is changed. The pair is rebuilt for the group the user already has, so
// the change is a change of password and nothing else; the rest of the list is left as it is.
// An empty array is what comes back when the profile holds no such user.
QJsonArray usersWithPassword(const QJsonArray& users, const QString& user_name,
                             const SecureString& password);

//--------------------------------------------------------------------------------------------------
// The host_config form of the profile edit dialog, as a flat map of settings: presence of a key
// means the field is included in the profile, absence means the host keeps its own value. The
// keys are the leaf names of the payload (update_channel, update_server,
// update_check_frequency, auto_update_enabled, application_shutdown_disabled in "system";
// one_time_password, one_time_password_length, one_time_password_characters,
// one_time_password_expire, connect_confirmation, no_user_action,
// auto_confirmation_interval in "database"), with one unit change: auto_confirmation_interval
// stands in the map in seconds, as the form shows it, and in the payload in milliseconds, as
// the host stores it.
//
// application_shutdown_disabled is the former exclusion that is offered again: the host only
// ever sets it when the key is present, so a profile without it lets the host keep whatever
// it has - and the form writes it only as true (the checkbox is the inclusion), an explicit
// false remaining the JSON mode's business. preferred_video_capturer stays excluded.

// The payload of a host_config profile in Form mode: the keys of |form_result| (what
// hostConfigFromSettings builds from the form) over |base| (what the JSON view holds - the
// payload the dialog was opened with). Every key the form knows is the form's to decide: its
// value wins when the field is included, and the key leaves the profile when the field is not
// checked - exactly what replacing the whole payload did for those keys. Every key outside the
// form (the users, the port, a section a future version grows) is kept from |base|: opening a
// profile and pressing OK must not silently drop what the form cannot show.
QJsonObject hostConfigMerged(const QJsonObject& base, const QJsonObject& form_result);

//--------------------------------------------------------------------------------------------------
// The payload of a host_config profile built from the flat settings of the form. Sections with
// nothing in them are omitted; a settings map with nothing in it gives an empty object.
QJsonObject hostConfigFromSettings(const QJsonObject& settings);

// The flat settings of the form read out of a host_config payload. Keys the form does not offer
// are not carried over - the form writes what it shows. False when the payload is not an object.
bool hostConfigToSettings(const QJsonObject& payload, QJsonObject* settings);

// Which rule of checkHostConfigSettings refused the settings, or kNone when they stand. The
// dialog turns the reason into words of its own, so the rules themselves stay in one place
// and the message can name what is actually wrong.
enum class HostConfigSettingsError
{
    kNone,
    kEmpty,
    kUpdateCheckFrequency,
    kOneTimePasswordLength,
    kOneTimePasswordCharacters,
    kOneTimePasswordExpire,
    kAutoConfirmationInterval,
    kPasswordPairIncomplete,
    kPasswordPairFormat
};

// The settings checked against every rule of hostConfigSettingsValid, in the order the rules
// stand there, with the first refusal reported.
HostConfigSettingsError checkHostConfigSettings(const QJsonObject& settings);

// Whether the flat settings can go out as a profile: at least one field, the check frequency
// one of the values the host accepts (1, 7 or 30 days), every number non-negative, and the
// one-time password lifetime - when included - positive.
bool hostConfigSettingsValid(const QJsonObject& settings);

} // namespace RouterProfileParams

#endif // CLIENT_DESKTOP_MANAGEMENT_ROUTER_PROFILE_PARAMS_H
