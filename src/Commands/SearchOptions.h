#pragma once

constexpr Scintilla::FindOption         operator&(Scintilla::FindOption lhs, Scintilla::FindOption rhs) noexcept
{
    return static_cast<Scintilla::FindOption>(static_cast<int>(lhs) & static_cast<int>(rhs));
}

namespace
{
constexpr int          TIMER_INFOSTRING                 = 100;
constexpr int          TIMER_SUGGESTION                 = 101;
constexpr int          TIMER_SEARCHRESULTS              = 102;
constexpr unsigned int SF_SEARCHSUBFOLDERS              = 1;
constexpr unsigned int SF_SEARCHFORFUNCTIONS            = 2;
// Limit the max search results so as not to crash by running out of memory or allowed memory.
constexpr int          MAX_SEARCHRESULTS                = 10000;

// The maximum for these values is set by the user in the config file.
// These are just the default maximums.
constexpr int          DEFAULT_MAX_SEARCH_STRINGS       = 20;
constexpr int          DEFAULT_MAX_REPLACE_STRINGS      = 20;
constexpr int          DEFAULT_MAX_SEARCHFOLDER_STRINGS = 20;
constexpr int          DEFAULT_MAX_SEARCHFILE_STRINGS   = 20;
// The batch size and progress interval determine how much data to buffer up and
// when to flush the buffer - even if it is not full by the time the interval has expired.
// If the time limit is too high it may appear like nothing is happening
// for search patterns that take a long time to find results.
// If the batch size is too high, excessive memory use may occur.
// If the interval time or batch size is too low, performance may be affected
// because the message delivery and progress reporting mechanism may
// become more of a bottle-neck in performance than time taken to find results.
constexpr auto         PROGRESS_UPDATE_INTERVAL         = std::chrono::seconds(3);
constexpr size_t       MAX_DATA_BATCH_SIZE              = 1000;
constexpr auto         MATCH_COLOR                      = RGB(0xFF, 0, 0); // Red.

}
