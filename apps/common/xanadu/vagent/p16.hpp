#ifndef COMMON_XANADU_VAGENT_P16_HPP
#define COMMON_XANADU_VAGENT_P16_HPP

// VAgent's P16 ceremony implements the mesh's checkpoint-turn ceremony
// (`CheckpointFlag`, `CheckpointCeremony`, defined in
// `vortex/checkpoint_ceremony.hpp`, the layer that drives it). `p16.cpp`'s
// EngineP16Ceremony is installed per actor via
// `MeshActorRuntime::setCheckpointCeremony`. The names are brought into
// `xanadu::vagent::` for the implementation side; the dependency points down.

#include "common/xanadu/vortex/checkpoint_ceremony.hpp"

namespace xanadu::vagent {

using zigzag::vortex::CheckpointCeremony;
using zigzag::vortex::CheckpointFlag;

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_P16_HPP
