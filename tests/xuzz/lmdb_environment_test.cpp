/**
 * @file lmdb_environment_test.cpp
 * @brief Programs that open one LMDB environment at once do not get in each
 *        other's way, in each place that keeps one.
 *
 * What would have been caught: the last process to close an environment
 * destroys its mutexes, and one that opened it at that moment failed with
 * "Invalid argument".
 */
#include <gtest/gtest.h>

#include <lmdb.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <functional>
#include <memory>
#include <ostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/author_catalog.hpp"
#include "common/xanadu/lmdb_cache.hpp"
#include "common/xanadu/lmdb_environment.hpp"
#include "common/xanadu/publication.hpp"
#include "common/xanadu/publication_inbox.hpp"
#include "common/xanadu/publication_outbox.hpp"
#include "common/xanadu/publication_subscriptions.hpp"

namespace {

namespace fs = std::filesystem;

/// Runs @p work in @p processes at once; whether all came to its end.
bool together(const int processes, const std::function<void()> &work) {
  std::vector<pid_t> children;
  for (int i = 0; i < processes; ++i) {
    const auto child = fork();
    if (child < 0) ADD_FAILURE() << "no process";
    if (child > 0) children.push_back(child);
    if (child != 0) continue;
    try {
      work();
      _exit(0);
    } catch (const std::exception &error) {
      std::fprintf(stderr, "%s\n", error.what());
    }
    _exit(1);
  }
  bool ended = true;
  for (const auto child : children) {
    int status = 0;
    ended      = waitpid(child, &status, 0) == child && WIFEXITED(status) &&
            WEXITSTATUS(status) == 0 && ended;
  }
  return ended;
}

xanadu::LmdbEnvironment opened(const fs::path &directory) {
  auto env = xanadu::openLmdb(directory);
  if (!env) throw std::runtime_error(mdb_strerror(env.error()));
  return std::move(*env);
}

void write(MDB_env *const env) {
  MDB_txn *txn = nullptr;
  if (const int code = mdb_txn_begin(env, nullptr, 0, &txn);
      code != MDB_SUCCESS)
    throw std::runtime_error(mdb_strerror(code));
  mdb_txn_abort(txn);
}

class LmdbEnvironmentTest : public testing::Test {
public:
  fs::path root = test_support::scratchRoot() / "lmdb_environment";

protected:
  void SetUp() override {
    fs::remove_all(root);
    fs::create_directories(root);
  }
  void TearDown() override {
    for (const auto &entry : fs::directory_iterator(root.parent_path()))
      if (entry.path().filename().string().starts_with("lmdb_"))
        fs::remove_all(entry.path());
  }
};

TEST_F(LmdbEnvironmentTest, ProcessesOpenAndCloseInTurn) {
  EXPECT_TRUE(together(4, [&] {
    for (int i = 0; i < 500; ++i) write(opened(root).get());
  }));
}

TEST_F(LmdbEnvironmentTest, OneThatStaysOpenKeepsNobodyWaiting) {
  const auto held = opened(root);
  const auto from = std::chrono::steady_clock::now();
  EXPECT_TRUE(together(2, [&] {
    alarm(30);
    for (int i = 0; i < 20; ++i) write(opened(root).get());
  }));
  EXPECT_LT(std::chrono::steady_clock::now() - from, std::chrono::seconds{20});
  write(held.get());
}

// The file locks that say who closes last belong to the process, so closing one
// of two environments destroyed the mutexes of the other.
TEST_F(LmdbEnvironmentTest, OneOfTwoThatClosesLeavesTheOther) {
  const auto kept = opened(root);
  for (int i = 0; i < 3; ++i) {
    write(opened(root).get());
    write(kept.get());
  }
  EXPECT_TRUE(together(2, [&] { write(opened(root).get()); }));
  write(kept.get());
}

TEST_F(LmdbEnvironmentTest, AnEnvironmentMadeAgainIsAnother) {
  const auto gone = opened(root);
  fs::remove_all(root);
  fs::create_directories(root);
  const auto made = opened(root);
  EXPECT_NE(gone.get(), made.get());
  write(made.get());
}

TEST_F(LmdbEnvironmentTest, AFailedOpenIsAnError) {
  const auto missing = xanadu::openLmdb(root, {.flags = MDB_RDONLY});
  ASSERT_FALSE(missing.has_value());
  EXPECT_EQ(missing.error(), ENOENT);
}

TEST_F(LmdbEnvironmentTest, ThreadsOpenAndCloseOne) {
  std::vector<std::jthread> threads;
  for (int i = 0; i < 4; ++i)
    threads.emplace_back([&] {
      for (int turn = 0; turn < 200; ++turn)
        EXPECT_NO_THROW(write(opened(root).get()));
    });
}

// Each open document has a cache of its own over the one directory.
TEST_F(LmdbEnvironmentTest, ACacheOutlivesAnother) {
  const xanadu::InfoHash hash{};
  xanadu::LMDBContentCache kept(root, 1 << 20);
  {
    xanadu::LMDBContentCache closed(root, 1 << 20);
  }
  EXPECT_TRUE(kept.put_piece(hash, 0, "a piece"));
}

TEST_F(LmdbEnvironmentTest, NoTwoProcessesReserveOneSequenceNumber) {
  const auto publisher = xanadu::createMutableKeys().publicKey;
  constexpr int each   = 200;
  EXPECT_TRUE(together(4, [&] {
    for (int i = 0; i < each; ++i)
      (void)xanadu::reservePublicationSequence(root, publisher, "doc");
  }));
  EXPECT_EQ(xanadu::reservePublicationSequence(root, publisher, "doc"),
            4 * each + 1);
}

struct Keeper {
  const char *name;
  void (*openAndClose)(const fs::path &directory);

  friend void PrintTo(const Keeper &keeper, std::ostream *out) {
    *out << keeper.name;
  }
};

class LmdbKeeperTest : public LmdbEnvironmentTest,
                       public testing::WithParamInterface<Keeper> {};

TEST_P(LmdbKeeperTest, OpensInManyProcessesAtOnce) {
  EXPECT_TRUE(together(4, [&] {
    for (int i = 0; i < 100; ++i) GetParam().openAndClose(root);
  }));
}

INSTANTIATE_TEST_SUITE_P(
    All, LmdbKeeperTest,
    testing::Values(
        Keeper{"Catalog",
               [](const fs::path &directory) {
                 (void)xanadu::retainedAuthorCatalogs(directory);
               }},
        Keeper{"Outbox",
               [](const fs::path &directory) {
                 xanadu::PublicationOutbox::Options options;
                 options.directory = directory;
                 const xanadu::PublicationOutbox outbox(std::move(options));
               }},
        Keeper{"Subscriptions",
               [](const fs::path &directory) {
                 xanadu::PublicationInbox inbox(
                     {.directory = directory.parent_path() /
                                   ("lmdb_inbox_" + std::to_string(getpid()))});
                 const xanadu::PublicationSubscriptions subscriptions(
                     {.directory = directory, .inbox = &inbox});
               }},
        Keeper{"Cache",
               [](const fs::path &directory) {
                 const xanadu::LMDBContentCache cache(directory, 1 << 20);
               }}),
    [](const auto &each) { return std::string{each.param.name}; });

} // namespace
