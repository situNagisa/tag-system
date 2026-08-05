#line 1 "c:/Users/JDHC/projects/taglens/src/main.cpp"
// taglens server: tag store + task aggregation + static web UI over localhost.
//
// Threading model: one accept loop (http.cpp) + one background sync thread.
// `mu` guards store / tasks / config / sync statuses. The slow half of a sync
// (subprocess fetches) runs WITHOUT the lock; only the merge takes it.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <print>
#include <string>
#include <thread>
#include <vector>

