#pragma once
class QCommandLineParser;

namespace cs {

/// What can be given on the command line; docs/user/reference.md lists it for the user.
void addOptions(QCommandLineParser& args);

}  // namespace cs
