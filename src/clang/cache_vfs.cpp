// SPDX-License-Identifier: GPL-3.0-or-later
#include "clang/cache_vfs.h"
#include "core/prune/extract.h"
#include "core/profile/sha256.h"
#include "resources.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include <sstream>

namespace distill {
namespace {
using namespace llvm;
using namespace llvm::vfs;
using prune_cache::pack;
thread_local prune_cache::Recording* recording = nullptr;
std::string error(std::error_code ec) {
  return pack({ec.category().name(),std::to_string(ec.value())});
}
std::string statusValue(const ErrorOr<Status>& result, InMemoryFileSystem& memory, StringRef path) {
  if (!result) return pack({"error",error(result.getError())});
  const auto& s = *result;
  const auto m = memory.status(path);
  // InMemoryFileSystem allocates fresh process-local IDs on each construction.
  // Their only observable property is equality: the immutable embedded tree
  // has one node per normalized path, and no aliases or hard links.
  const auto id = m && m->getUniqueID() == s.getUniqueID() ? pack({"embedded",m->getName().str()}) :
      pack({"physical",std::to_string(s.getUniqueID().getDevice()),std::to_string(s.getUniqueID().getFile())});
  return pack({"ok",s.getName().str(),id,std::to_string(static_cast<int>(s.getType())),
      std::to_string(s.getSize()),std::to_string(s.getLastModificationTime().time_since_epoch().count()),
      std::to_string(s.getUser()),std::to_string(s.getGroup()),std::to_string(static_cast<unsigned>(s.getPermissions())),
      s.ExposesExternalVFSPath ? "1" : "0"});
}
std::string stringValue(const ErrorOr<std::string>& s) {
  return s ? pack({"ok",*s}) : pack({"error",error(s.getError())});
}
std::string bufferValue(const ErrorOr<std::unique_ptr<MemoryBuffer>>& b) {
  if (!b) return pack({"error",error(b.getError())});
  return pack({"ok",distill::detail::sha256((*b)->getBuffer().str()),(*b)->getBufferIdentifier().str()});
}
struct Listing {
  std::vector<directory_entry> entries;
  std::error_code beginError, incrementError;
  std::string value() const {
    std::vector<std::string> f{error(beginError),error(incrementError)};
    for (const auto& e : entries) f.push_back(pack({e.path().str(),std::to_string(static_cast<int>(e.type()))}));
    // Preserve enumeration order as well: Clang can observe it. The observation
    // set is order independent, but the result of an individual query is exact.
    return pack(f);
  }
};
Listing list(FileSystem& fs, const Twine& path) {
  Listing l;
  auto it = fs.dir_begin(path,l.beginError);
  for (directory_iterator end; !l.beginError && !l.incrementError && it != end; it.increment(l.incrementError)) {
    if (l.entries.size() == 100000) cacheRefuse("directory listing limit");
    l.entries.push_back(*it);
  }
  return l;
}
class ListedDirectory final : public llvm::vfs::detail::DirIterImpl {
  Listing listing;
  std::size_t next = 0;
public:
  explicit ListedDirectory(Listing l) : listing(std::move(l)) { increment(); }
  std::error_code increment() override {
    if (next < listing.entries.size()) { CurrentEntry = listing.entries[next++]; return {}; }
    CurrentEntry = {}; return listing.incrementError;
  }
};
class RecordedFile final : public File {
  std::unique_ptr<File> file;
  IntrusiveRefCntPtr<InMemoryFileSystem> memory;
  prune_cache::Recording& log;
  std::string path, mode;
  bool closed = false;
  void add(std::string op, std::string arg, std::string value) {
    log.add({std::move(op),path,pack({mode,std::move(arg)}),std::move(value)});
  }
public:
  RecordedFile(std::unique_ptr<File> f, IntrusiveRefCntPtr<InMemoryFileSystem> m,
               prune_cache::Recording& l, std::string p, std::string kind)
      : file(std::move(f)), memory(std::move(m)), log(l), path(std::move(p)), mode(std::move(kind)) {}
  ~RecordedFile() override { if (!closed) close(); }
  ErrorOr<Status> status() override {
    auto s = file->status(); add("file-status","",statusValue(s,*memory,path)); return s;
  }
  ErrorOr<std::string> getName() override {
    auto s = file->getName(); add("file-name","",stringValue(s)); return s;
  }
  ErrorOr<std::unique_ptr<MemoryBuffer>> getBuffer(const Twine& name, int64_t size = -1,
                                                  bool zero = true, bool volatileFile = false) override {
    auto b = file->getBuffer(name,size,zero,volatileFile);
    add("file-buffer",pack({name.str(),std::to_string(size),zero ? "1" : "0",volatileFile ? "1" : "0"}),bufferValue(b));
    return b;
  }
  std::error_code close() override {
    auto ec = file->close(); closed = true; add("file-close","",error(ec)); return ec;
  }
protected:
  void setPath(const Twine& p) override {
    log.refuse("File::setPath");
    auto f = File::getWithPath(ErrorOr<std::unique_ptr<File>>(std::move(file)),p);
    if (f) file = std::move(*f);
  }
};
class RecordingFileSystem final : public ProxyFileSystem {
  IntrusiveRefCntPtr<InMemoryFileSystem> memory;
  prune_cache::Recording& log;
  void add(std::string op, std::string path, std::string value, std::string arg = {}) const {
    log.add({std::move(op),std::move(path),std::move(arg),std::move(value)});
  }
  ErrorOr<std::unique_ptr<File>> open(const Twine& p, bool binary) {
    auto f = binary ? getUnderlyingFS().openFileForReadBinary(p) : getUnderlyingFS().openFileForRead(p);
    const std::string mode = binary ? "binary" : "text";
    add("open",p.str(),f ? "ok" : error(f.getError()),mode);
    if (!f) return f.getError();
    // Reject devices, FIFOs and other streams; content reads must be repeatable.
    const auto s = (*f)->status();
    if (!s || !s->isRegularFile()) log.refuse("non-regular or unreadable file");
    else add("status",p.str(),statusValue(s,*memory,p.str()));
    return std::unique_ptr<File>(new RecordedFile(std::move(*f),memory,log,p.str(),mode));
  }
public:
  RecordingFileSystem(IntrusiveRefCntPtr<FileSystem> fs, IntrusiveRefCntPtr<InMemoryFileSystem> m,
                      prune_cache::Recording& l) : ProxyFileSystem(std::move(fs)), memory(std::move(m)), log(l) {}
  ErrorOr<Status> status(const Twine& p) override {
    auto s = getUnderlyingFS().status(p);
    add("status",p.str(),statusValue(s,*memory,p.str())); return s;
  }
  ErrorOr<std::unique_ptr<File>> openFileForRead(const Twine& p) override { return open(p,false); }
  ErrorOr<std::unique_ptr<File>> openFileForReadBinary(const Twine& p) override { return open(p,true); }
  directory_iterator dir_begin(const Twine& p, std::error_code& ec) override {
    auto l = list(getUnderlyingFS(),p); ec = l.beginError;
    add("directory",p.str(),l.value());
    return directory_iterator(std::make_shared<ListedDirectory>(std::move(l)));
  }
  ErrorOr<std::string> getCurrentWorkingDirectory() const override {
    auto s = getUnderlyingFS().getCurrentWorkingDirectory(); add("cwd","",stringValue(s)); return s;
  }
  std::error_code setCurrentWorkingDirectory(const Twine& p) override {
    log.refuse("setCurrentWorkingDirectory"); return getUnderlyingFS().setCurrentWorkingDirectory(p);
  }
  std::error_code getRealPath(const Twine& p, SmallVectorImpl<char>& out) override {
    // Callers can supply a non-empty output; include it in the query.
    const std::string before(out.begin(),out.end());
    auto ec = getUnderlyingFS().getRealPath(p,out);
    add("real-path",p.str(),pack({error(ec),std::string(out.begin(),out.end())}),before); return ec;
  }
  bool exists(const Twine& p) override {
    auto b = getUnderlyingFS().exists(p); add("exists",p.str(),b ? "1" : "0"); return b;
  }
  std::error_code isLocal(const Twine& p, bool& result) override {
    auto ec = getUnderlyingFS().isLocal(p,result);
    add("local",p.str(),ec ? pack({error(ec)}) : pack({error(ec),result ? "1" : "0"})); return ec;
  }
  std::error_code makeAbsolute(SmallVectorImpl<char>& p) const override {
    const std::string before(p.begin(),p.end());
    auto ec = getUnderlyingFS().makeAbsolute(p);
    add("absolute",before,pack({error(ec),std::string(p.begin(),p.end())})); return ec;
  }
  void visitChildFileSystems(VisitCallbackTy callback) override {
    log.refuse("visitChildFileSystems exposes underlying filesystem"); ProxyFileSystem::visitChildFileSystems(callback);
  }
protected:
  void printImpl(raw_ostream& out, PrintType type, unsigned indent) const override {
    log.refuse("filesystem printing"); getUnderlyingFS().print(out,type,indent);
  }
};
struct Tree {
  IntrusiveRefCntPtr<InMemoryFileSystem> memory = makeIntrusiveRefCnt<InMemoryFileSystem>();
  IntrusiveRefCntPtr<OverlayFileSystem> overlay = makeIntrusiveRefCnt<OverlayFileSystem>(getRealFileSystem());
  Tree() {
    overlay->pushOverlay(memory);
    for (const auto& r : resources()) {
      auto path = std::string(pruningResourceDirectory) + "/include/" + r.path;
      memory->addFile(path,0,MemoryBuffer::getMemBuffer(StringRef(reinterpret_cast<const char*>(r.data),r.size),path));
    }
  }
};
std::optional<std::string> evaluate(Tree& tree, const prune_cache::Observation& o) {
  auto& fs = *tree.overlay;
  if (o.operation == "status") return statusValue(fs.status(o.path),*tree.memory,o.path);
  if (o.operation == "exists") return fs.exists(o.path) ? "1" : "0";
  if (o.operation == "cwd") return stringValue(fs.getCurrentWorkingDirectory());
  if (o.operation == "directory") return list(fs,o.path).value();
  if (o.operation == "real-path" || o.operation == "native-real-path") {
    SmallString<256> out(o.argument);
    auto ec = o.operation == "real-path" ? fs.getRealPath(o.path,out) : llvm::sys::fs::real_path(o.path,out);
    return pack({error(ec),std::string(out)});
  }
  if (o.operation == "absolute") {
    SmallString<256> out(o.path); auto ec = fs.makeAbsolute(out); return pack({error(ec),std::string(out)});
  }
  if (o.operation == "local") {
    bool result = false; auto ec = fs.isLocal(o.path,result);
    return ec ? pack({error(ec)}) : pack({error(ec),result ? "1" : "0"});
  }
  if (o.operation == "open") {
    if (o.argument != "binary" && o.argument != "text") return {};
    const auto s = fs.status(o.path);
    if (s && !s->isRegularFile()) return {};
    auto f = o.argument == "binary" ? fs.openFileForReadBinary(o.path) : fs.openFileForRead(o.path);
    return f ? "ok" : error(f.getError());
  }
  if (o.operation.starts_with("file-")) {
    auto args = prune_cache::unpack(o.argument);
    if (!args || args->size() != 2 || ((*args)[0] != "text" && (*args)[0] != "binary")) return {};
    const auto s = fs.status(o.path);
    if (!s || !s->isRegularFile()) return {};
    auto f = (*args)[0] == "binary" ? fs.openFileForReadBinary(o.path) : fs.openFileForRead(o.path);
    if (!f) return {};
    if (o.operation == "file-status") return statusValue((*f)->status(),*tree.memory,o.path);
    if (o.operation == "file-name") return stringValue((*f)->getName());
    if (o.operation == "file-close") return error((*f)->close());
    if (o.operation == "file-buffer") {
      auto a = prune_cache::unpack((*args)[1]);
      if (!a || a->size() != 4 || ((*a)[2] != "0" && (*a)[2] != "1") || ((*a)[3] != "0" && (*a)[3] != "1")) return {};
      int64_t size; if (StringRef((*a)[1]).getAsInteger(10,size) || size < -1) return {};
      return bufferValue((*f)->getBuffer((*a)[0],size,(*a)[2] == "1",(*a)[3] == "1"));
    }
  }
  return {};
}
} // namespace
CacheRecordingScope::CacheRecordingScope(prune_cache::Recording* r) : previous(recording) { recording = r; }
CacheRecordingScope::~CacheRecordingScope() { recording = previous; }
bool cacheRecording() { return recording && recording->refusal.empty(); }
void cacheRefuse(std::string reason) { if (recording) recording->refuse(std::move(reason)); }
void cacheMacro(StringRef name) {
  if (name == "__DATE__" || name == "__TIME__" || name == "__TIMESTAMP__") cacheRefuse("time-dependent macro: " + name.str());
}
IntrusiveRefCntPtr<FileSystem> pruningFileSystem(bool record) {
  Tree tree;
  if (record && recording) return makeIntrusiveRefCnt<RecordingFileSystem>(tree.overlay,tree.memory,*recording);
  return tree.overlay;
}
prune_cache::Evaluator pruningObservationEvaluator() {
  auto tree = std::make_shared<Tree>();
  return [tree](const prune_cache::Observation& o) { return evaluate(*tree,o); };
}
std::error_code pruningRealPath(const Twine& p, SmallVectorImpl<char>& out) {
  const std::string before(out.begin(),out.end());
  auto ec = llvm::sys::fs::real_path(p,out);
  if (recording) recording->add({"native-real-path",p.str(),before,pack({error(ec),std::string(out.begin(),out.end())})});
  return ec;
}
} // namespace distill
