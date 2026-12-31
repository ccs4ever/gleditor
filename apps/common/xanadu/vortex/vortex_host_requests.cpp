/**
 * @file vortex_host_requests.cpp
 * @brief HostRequest: the one way a program asks its host to do something.
 *
 * The host offers services by name (VortexVM::setHostService). A request runs
 * the service and goes on with its answer, or stops the run until the host
 * gives one (answerRequest). A call into another module runs on the calling
 * cursor, so a request made anywhere below reaches the same host.
 */
#include "common/xanadu/vortex/vortex_vm.hpp"

#include <algorithm>

namespace zigzag::vortex {

namespace {

constexpr std::string_view kIllFormed =
    "HostRequest takes the service's name, a text of the program, and then "
    "one cell for each argument";

} // namespace

HostService VortexVM::setHostService(std::string name, HostService service) {
  HostService replaced;
  if (const auto found = hostServices_.find(name); found != hostServices_.end())
    replaced = std::move(found->second.call);
  if (service)
    hostServices_.insert_or_assign(std::move(name),
                                   HeldHostService{std::move(service)});
  else
    hostServices_.erase(name);
  return replaced;
}

ExecutionResult VortexVM::executeHostRequest(const CellRef opcode,
                                             std::vector<CellValue> &outputs) {
  const auto fail = [opcode](std::string message, const FaultKind kind) {
    return ExecutionResult{.success       = false,
                           .failingClause = opcode,
                           .errorMessage  = std::move(message),
                           .fault         = kind};
  };
  const auto request = requestOf(opcode);
  if (!request) return fail(std::string{kIllFormed}, FaultKind::InvalidState);
  if (allowedHostServices_ &&
      !std::ranges::contains(*allowedHostServices_,
                             std::string{kHostServicePrefix} +
                                 request->service))
    return fail("the program asks its host for " + request->service +
                    ", which its sandbox does not list",
                FaultKind::Refused);
  const auto offered = hostServices_.find(request->service);
  if (offered == hostServices_.end())
    return fail("the program asks its host for " + request->service +
                    ", which this host does not offer",
                FaultKind::MissingService);
  // A copy: the service may replace or remove itself.
  const HostService service = offered->second.call;
  const auto answer         = [&] {
    // While a provider runs, a step or run of the VM fails by name.
    struct Scope {
      bool &flag;
      bool before;
      explicit Scope(bool &active) : flag(active), before(active) {
        flag = true;
      }
      ~Scope() { flag = before; }
    } const scope(relationProviderActive_);
    return service(HostRequest{.service   = request->service,
                                       .arguments = request->arguments,
                                       .core      = core_});
  }();
  if (!answer) return fail(answer.error(), FaultKind::Refused);
  if (std::holds_alternative<AnswerLater>(*answer)) {
    auto waits =
        fail("the program waits for its host to answer " + request->service,
             FaultKind::Unsupported);
    waits.waiting = true;
    return waits;
  }
  const auto cell = std::get<std::optional<CellRef>>(*answer);
  if (cell && !core_.arena().contains(*cell))
    return fail("the host answered " + request->service +
                    " with a cell the arena does not hold",
                FaultKind::Internal);
  if (!outputsOf(opcode).empty())
    outputs.push_back(cell ? CellValue{CellReference{.cell = *cell}}
                           : CellValue{Absent{}});
  return {};
}

std::optional<VortexVM::PendingRequest>
VortexVM::pendingRequest(const CellRef cursor) const {
  const auto op = getCursorOpcode(cursor);
  if (!op || getOpcodeKind(*op) != OpcodeKind::HostRequest) return std::nullopt;
  return requestOf(*op);
}

std::expected<void, std::string>
VortexVM::answerRequest(const CellRef cursor,
                        const std::optional<CellRef> answer) {
  if (executing()) return std::unexpected("the VM is running a step");
  if (!pendingRequest(cursor))
    return std::unexpected("the run waits for no answer of its host");
  if (answer && !core_.arena().contains(*answer))
    return std::unexpected("the answer is not a cell of the arena");
  const CellRef op = *getCursorOpcode(cursor);
  if (const auto slots = outputsOf(op); !slots.empty())
    writeCellReferences(slots,
                        {answer ? CellValue{CellReference{.cell = *answer}}
                                : CellValue{Absent{}}});
  setCursorOpcode(cursor,
                  core_.arena().linked(op, core_.dims().spin, DimVector::POS));
  return {};
}

} // namespace zigzag::vortex
