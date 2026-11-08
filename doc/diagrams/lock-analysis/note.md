Your grep over-counts by 3×
643 mentions across 45 non-test files, but only 204 are actual lock acquisitions:


LOCK / WITH_LOCK(cs_main)         204   ← real runtime cost
EXCLUSIVE_LOCKS_REQUIRED          152   ← compile-time contract, zero cost
AssertLockHeld                    103
GUARDED_BY / LOCKS_EXCLUDED / …   184
Two thirds is documentation. validation.h has 102 mentions and zero acquisitions. Your command also missed *.h, which is where most annotations live.

## The per-file shape tells the story before the trees do

validation.cpp: 62 AssertLockHeld vs 26 acquisitions — one caller opens, dozens run inside.
net_processing.cpp: 34 acquisitions, the most anywhere. Message handling opens scopes; consensus is handed the lock, never takes it.
node/ctam_sync.h: 12 annotations, all negative (LOCKS_EXCLUDED / AssertLockNotHeld), zero acquisitions. The commit path's discipline is in its type signatures. The verify path has no annotations at all — which is how it drifted.

## The tree
ProcessNewBlockHeaders takes LOCK(cs_main) at validation.cpp:4432 once for the whole batch, then descends 4 levels to CheckCtamProofOfWork — the last function carrying a lock annotation. Past it Clang's analysis is blind, and FOLLOW_ALL=1 shows why that matters: six distinct REST entry points (Status, GetBranch, CreateBranch, RewindBranch, PostCtaSha256Message, DeleteBranch) all converging on RequestJSON, which takes a second mutex and blocks on a socket. Real nesting:


cs_main → GetCtamVerificationGenerationMutex() → m_transport_mutex → socket
Run the same tool on CommitConnectedBlock — the path that actually destroys state — and it holds cs_main for two instructions before releasing it and doing all REST work off-lock. The read-only path holds the global lock longer than the destructive one. That table is the finding, produced mechanically rather than argued.

## One thing to be careful with
I wrote §6 as an explicit limitations section because the tool produces confident-looking output that is wrong in three ways. The most important: it is scope-unaware. Querying "is anything LOCKS_EXCLUDED reachable from a lock scope?" returns ~30 hits, and every one I inspected is a false positive — CommitConnectedBlock → EnsureCtamAlignedTo gets flagged, but that call is in the m_dirty early-return branch which returns before the lock is ever taken. Nothing in the document is a detected lock-ordering bug; real detection needs clang-query, not regexes. Every claim in the two main trees I confirmed by opening the file.