/**
 * @file limits_registry_test.cpp
 * @brief Card L0 of design/projects/limits-as-settings.md: the limit registry,
 * its seeder and reader, live re-application on a host, the per-row override,
 * and the read-only settings-store opener.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "common/ui/vortex_host.hpp"
#include "common/xanadu/limits.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/user_permascroll.hpp"

namespace {

using testing::HasSubstr;
using testing::StartsWith;
namespace fs = std::filesystem;

/// What a row was seeded with before the registry: its key then, its key now
/// (a rename), and its default. Written out here, not read from the registry,
/// so a changed default or a lost row fails.
struct Seeded {
  std::string_view key;
  std::int64_t fallback;
};

constexpr Seeded kMigrated[]{
    {"vortex.module.max_closure_cells", 200'000},
    {"vortex.module.max_compiler_closure_cells", 2'000'000},
    {"vortex.module.max_manifest_bytes", 4'194'304},
    {"vortex.module.max_descriptor_records", 65'536},
    {"vortex.module.max_dependencies", 1024},
    {"vortex.abi.max_handles", 1'048'576},
    {"vortex.abi.max_scope_depth", 128},
    {"vortex.abi.reclaim_cells", 16'384},
    {"vortex.call.max_fuel", 100'000'000},
    {"vortex.call.max_cells", 1'048'576},
    {"vortex.call.max_scratch_bytes", 67'108'864},
    {"vortex.call.max_depth", 128},
    {"vortex.call.max_cycles", 100'000},
    {"vortex.goal.max_iterations", 100'000},
    {"vortex.mesh.max_artifact_nodes", 512},
    {"vortex.frame.max_depth", 128},
    {"vortex.logic.max_cycles", 10'000'000}, // was vortex.logic_max_cycles
    {"vql.shape.max_rules", 4096},
    {"vql.shape.max_depth", 128},
    {"vql.path.max_steps", 64},
    {"vql.reclaim.trigger_cells", 16'384},
    {"vortex.scheduler.cycle_budget", 1000}, // was vortex.cycle_budget
    {"vortex.scheduler.gc_interval_frames",
     300}, // was vortex.gc_interval_frames
    {"vagent.executor.ready_per_message", 4},
    {"vagent.executor.journal_size", 64},
    {"vagent.executor.condition_turn_fuel", 256},
    {"vagent.executor.max_intentions", 32},
    {"vagent.executor.max_timers", 16},
    {"vagent.executor.max_pending", 64},
    {"vagent.executor.max_host_deliveries", 64},
    {"vagent.executor.max_clauses_per_predicate", 64},
    {"vagent.executor.max_clauses_per_goal", 64},
    {"vagent.executor.reclaim_deadline", 64},
    {"vagent.executor.max_live_cells", 0},
    {"vagent.executor.compact_every", 0},
    {"vagent.executor.intention_backoff_turns", 2},
    {"vagent.executor.max_intention_faults", 3},
    {"vagent.executor.send_retries", 5},
    {"vagent.executor.send_retry_interval_turns", 1},
    {"vagent.executor.maintain_backoff_turns", 1},
    {"vagent.executor.max_register_ops", 512},
    {"vagent.executor.max_pending_registers", 64},
    {"vagent.executor.max_registered_heads", 256},
    {"vagent.executor.max_register_replay_failures", 1},
    {"vagent.executor.default_turn_cycles", 100'000},
    {"vagent.executor.max_turn_cycles", 1'000'000},
    // Card L2.
    {"vortex.frame.max_locals_per_frame", 4'096},
    {"vortex.frame.max_descriptor_records", 8'192},
    {"vortex.frame.max_backing_cells", 1'048'576},
    {"vortex.frame.max_retained_groups_references", 1'048'576},
    {"vortex.logic.max_frame_depth", 1'000'000},
    {"vortex.logic.max_locals_per_frame", 65'536},
    {"vprolog.solve.max_solutions", 100},
    {"vortex.logic.max_provider_arity", 5},
    {"vortex.logic.max_relation_arity", 8},
    {"vortex.step.max_parameter_pipeline", 1'000},
    {"vortex.step.max_name_bytes", 65'536},
    {"vortex.run.max_cycles", 100'000},
    {"vortex.closure.max_descriptor_records", 8'192},
    {"vortex.closure.max_capture_streams", 64},
    {"vortex.closure.max_applied_streams", 64},
    {"vortex.closure.max_captured_refs", 1'000'000},
    {"vortex.closure.max_value_records", 1'000'000},
    {"vortex.closure.max_environment_records", 1'000'000},
    {"vortex.closure.max_values_created", 65'536},
    {"vortex.closure.max_environment_cells_created", 1'000'000},
    {"vortex.closure.max_invocation_refs", 1'000'000},
    {"vortex.closure.max_metadata_bytes", 1'024},
    {"vortex.closure.max_metadata_relations", 64},
    {"vortex.guard.max_guards", 128},
    {"vortex.guard.max_captured_cells", 1'048'576},
    {"vortex.guard.max_diagnostic_bytes", 1'024},
    {"vortex.guard.max_scopes", 128},
    {"vortex.guard.max_mutation_group_depth", 64},
    {"vortex.guard.max_group_participants", 1'024},
    {"vortex.guard.max_mutation_group_cycles", 1'000'000},
    {"vortex.choice.max_depth", 128},
    {"vortex.choice.max_snapshot_entries", 1'048'576},
    {"vortex.bindings.max_slots", 65'536},
    {"vortex.bindings.max_references", 1'000'000},
    {"vortex.bindings.max_descriptor_records", 1'000'001},
    {"vortex.bindings.max_metadata_bytes", 1'024},
    {"vortex.bindings.max_metadata_relations", 64},
    {"vortex.bindings.max_inspection_work", 1'000'000},
    {"vortex.bindings.max_restores", 65'536},
    {"vortex.bindings.max_restored_slots", 1'000'000},
    {"vortex.bindings.max_restored_references", 1'000'000},
    {"vortex.projection.max_rules", 4'096},
    {"vortex.projection.max_links_per_owner", 65'536},
    {"vortex.projection.max_snapshot_candidates", 65'536},
    {"vortex.projection.max_snapshot_work", 4'000'000},
    {"vortex.or_parallel.max_cycles", 100'000},
    {"vortex.or_parallel.max_path_steps", 65'535},
    {"vortex.io.max_input_bytes", 67'108'864},
    {"vortex.promote.max_cells", 65'536},
    {"vortex.epistemic.min_traversal_work", 65'536},
    {"vortex.epistemic.work_per_cycle", 64},
    {"vortex.epistemic.min_bytes", 1'048'576},
    {"vortex.epistemic.max_scope_depth", 32},
    {"vortex.epistemic.max_fields", 4'096},
    {"vortex.epistemic.max_nested_scopes", 32},
    {"vql.run.max_cycles", 100'000},
    {"vpl.run.max_cycles", 100'000},
    {"vlace.run.max_cycles", 100'000'000},
    {"vlace.eval.max_depth", 512},
    {"vql.compile.max_named_frame_variants", 1024},
    {"vql.compile.max_generated_opcodes", 100'000},
    {"vql.compile.max_frame_descriptor_records", 100'000},
    {"vql.compile.max_closed_functor_template_work", 1'000'000},
    {"vql.compile.max_closure_capture_work", 1'000'000},
    {"vql.compile.max_contract_emissions", 65'536},
    {"vql.contract.max_nodes", 65'536},
    {"vql.contract.max_nesting", 128},
    {"vql.static_functor.max_nodes", 100'000},
    {"vql.static_functor.max_depth", 256},
    {"vql.static_functor.max_work", 1'000'000},
    {"vql.frame_eligibility.max_nodes", 100'000},
    {"vql.frame_eligibility.max_depth", 256},
    {"vql.frame_eligibility.max_work", 1'000'000},
    {"vql.functor_capture.max_nodes", 100'000},
    {"vql.functor_capture.max_depth", 256},
    {"vql.shape.max_follow_depth", 64},
    {"vql.join.max_policy_bytes", 4096},
    {"vlace.expr.max_nesting", 1000},
    {"vql.parse.max_nesting", 256},
    {"vpl.parse.max_nesting", 256},
    {"vprolog.parse.max_nesting", 1024},
    {"vicon.parse.max_nesting", 256},
    {"lens.union.max_nesting", 64},
    {"config.json.max_nesting", 64},
    {"vlace.run.max_closure_values", 1 << 24},
    {"vlace.run.max_closure_environment_cells", 1 << 28},
    {"vagent.parse.max_tokens", 1'000'000},
    {"vagent.parse.max_depth", 256},
    {"vagent.check.max_inheritance_work", 1'000'000},
    {"vagent.check.max_purity_work", 1'000'000},
    {"vagent.check.max_resolution_work", 1'000'000},
    {"vagent.check.max_expression_depth", 256},
    {"vagent.check.max_expression_nodes", 1'000'000},
    {"vagent.check.max_declaration_depth", 256},
    {"vagent.check.max_type_depth", 256},
    {"vagent.check.max_ast_nodes", 1'000'000},
    {"vagent.check.max_expansion_depth", 64},
    {"vagent.check.max_splices", 10'000},
    {"vagent.compile.max_nodes", 65'536},
    {"vagent.compile.max_depth", 256},
    {"vagent.compile.static_fuel", 100'000},
    {"vagent.meta.max_entry_chain", 16},
    {"vagent.inlang.check_cycles", 10'000'000},
    {"vagent.inlang.emit_cycles", 10'000'000},
    {"vagent.image.cache_limit", 8},
    {"vagent.runtime.parse_max_nesting", 200},
    {"vagent.runtime.max_host_event_rounds", 8},
    {"vagent.runtime.max_timer_catch_up", 64},
    {"vagent.runtime.max_tracked_floors", 4096},
    {"vagent.runtime.max_message_value_bytes", 32768},
    {"vagent.runtime.max_cancelled", 1024},
    {"vagent.runtime.max_rebase_answers", 64},
    {"vagent.runtime.max_pending_device_reports", 16},
    {"vagent.runtime.max_pending_settles", 4096},
    {"vagent.runtime.max_peer_budgets", 4096},
    {"vagent.runtime.max_health_grants", 16},
    {"vagent.runtime.max_health_grant_actions", 4096},
    {"vagent.runtime.max_health_grant_lifetime_hours", 24},
    {"vagent.runtime.local_max_cells", 1 << 22},
    {"vagent.runtime.local_max_solutions", 1 << 12},
    {"vagent.runtime.local_max_mailbox_bytes", 1 << 20},
    {"vagent.runtime.belief_event_depth", 16},
    {"vagent.runtime.condition_fuel", 1000},
    {"vagent.runtime.max_instructions", 10'000'000},
    {"vagent.runtime.admission_pause_ms", 30'000},
    {"vagent.maintain_backoff_ms", 30'000},
    {"vagent.send_retry_interval_ms", 1'000},
    {"vagent.cluster.max_message_bytes", 64LL * 1024 * 1024},
    {"vagent.cluster.egress_buffer_bytes", 16LL * 1024 * 1024},
    {"vagent.cluster.turns_per_poll", 16},
    {"vagent.cluster.cas_max_bytes", 10LL * 1024 * 1024 * 1024},
    {"vagent.cluster.max_package_bytes", 64LL * 1024 * 1024},
    {"vagent.cluster.max_pending_fetches", 32},
    {"vagent.cluster.max_pending_fetches_per_peer", 4},
    {"vagent.cluster.fetch_timeout_ms", 30'000},
    {"vagent.epistemic.max_sources", 128},
    {"vagent.epistemic.max_candidates", 1024},
    {"vagent.epistemic.scope_depth", 32},
    {"vagent.epistemic.nested_scopes", 8},
    {"vagent.epistemic.history", 4},
    {"vagent.epistemic.dedup", 16},
    {"vagent.epistemic.keys_per_source", 4},
    {"vagent.epistemic.ingress_queue", 64},
    {"vagent.epistemic.ingress_queue_per_source", 8},
    {"vagent.epistemic.outcome_log", 64},
    {"vagent.epistemic.cells", 24576},
    {"vagent.epistemic.ingest_per_wake", 4},
    {"vagent.epistemic.arena_slots", std::int64_t{1} << 30},
    {"vagent.epistemic.health_half_life", 32},
    {"vagent.epistemic.suspect_min_events", 8},
    {"vagent.epistemic.health_replay_ring", 8},
    {"vagent.epistemic.health_sequence_gap", 1024},
    {"vagent.epistemic.health_pending", 16},
    {"vagent.epistemic.health_pending_per_grant", 2},
    {"vagent.epistemic.control_per_wake", 32},
    {"vagent.epistemic.health_reasons", 3},
    {"vagent.epistemic.health_actions", 4},
    {"vagent.epistemic.time_class_half_life", 32},
    {"vagent.epistemic.common_cause_sources", 3},
    {"vagent.epistemic.common_cause_window_ms", 10000},
    {"vagent.epistemic.clock_lineage", 8},
    {"vagent.epistemic.steady_drift_ppm", 200},
    {"vagent.epistemic.wall_sync_uncertainty_ms", 100},
    {"vagent.epistemic.heartbeat_floor_ms", 100},
    {"vagent.epistemic.freeze_min_readings", 4},
    {"vagent.epistemic.health_device_reasons", 1},
    {"vagent.epistemic.health_evidence_reasons", 3},
    {"vagent.epistemic.report_interval_ms", 1000},
    {"vagent.epistemic.gate_half_life", 64},
    {"vagent.epistemic.gate_suspect_min_events", 16},
    {"vagent.epistemic.gate_fault_min_events", 48},
    {"vagent.epistemic.gate_slow_half_life", 4096},
    {"vagent.epistemic.gate_slow_min_events", 2048},
    {"vagent.epistemic.ledger_cap", 64},
    {"vagent.epistemic.ledger_global_cap", 256},
    {"vagent.epistemic.token_cap", 32},
    {"vagent.epistemic.token_retention_turns", 256},
    {"vagent.epistemic.verify_pending_life_turns", 128},
    {"vagent.epistemic.verify_retransmit_bound_turns", 64},
    {"vagent.epistemic.signed_message_bytes", 4096},
    {"vagent.epistemic.delegation_cache", 256},
    {"vagent.epistemic.verify_per_peer", 500},
    {"vagent.epistemic.wall_rollback_ms", 1000},
    {"vagent.epistemic.incarnation_step", 1024},
    {"vagent.epistemic.clock_drift_ppm", 100},
    {"vagent.epistemic.clock_pair_interval_ms", 1000},
    {"vagent.epistemic.clock_pair_timeout_ms", 2000},
    {"vagent.epistemic.max_path_lateness_ms", 5000},
    {"vagent.epistemic.sequence_gap_note", 64},
    // Card L6.
    {"arena.dimension_lookup.max_directory_cells", 4'096},
    {"arena.dimension_lookup.max_content_spans", 4'096},
    {"arena.dimension_lookup.max_bytes", 1'048'576},
    {"arena.dimension_lookup.max_work", 16'384},
    {"arena.prefix.max_slots", 1'000'000},
    {"arena.prefix.max_links", 4'000'000},
    {"arena.prefix.max_content_runs", 4'000'000},
    {"arena.prefix.max_shadows", 1'000'000},
    {"arena.prefix.max_dimensions", 100'000},
    {"arena.runtime_object.max_root_relations", 64},
    {"arena.runtime_object.max_mapping_work", 4'096},
    {"arena.frontier.max_steps", 100},
    {"lens.sqlite.max_blob_bytes", 65'536},
    {"lens.sqlite.statement_slice_ms", 5'000},
    {"lens.sqlite.busy_wait_ms", 250},
    {"quotation.resolve.max_cells", 10'000},
    {"quotation.resolve.max_op_bytes", 10'485'760},
    {"quotation.preview.max_cells", 500},
    {"quotation.preview.max_op_bytes", 10'485'760},
    {"quotation.overlay.max_cells", 200},
    {"quotation.overlay.max_op_bytes", 1'048'576},
    // L8: the evidence adapters, each value written from the code before L8.
    // capture.hpp CaptureLimits (before L8)
    {"evidence.capture.max_rows", 1000},
    {"evidence.capture.max_columns", 64},
    {"evidence.capture.max_pages", 16},
    {"evidence.capture.max_bytes", 1024 * 1024},
    {"evidence.capture.timeout_ms", 5000},
    // effect_adapter.hpp EffectLimits
    {"evidence.effect.timeout_ms", 5000},
    {"evidence.effect.max_output_bytes", 1024 * 1024},
    {"evidence.effect.max_input_bytes", 64 * 1024},
    {"evidence.effect.max_fields", 4096},
    {"evidence.effect.terminate_grace_ms", 100},
    // communications.hpp CommunicationBounds
    {"evidence.communication.max_records", 4096},
    {"evidence.communication.max_bytes", 8 * 1024 * 1024},
    {"evidence.communication.max_string_bytes", 1024 * 1024},
    {"evidence.communication.max_parts", 256},
    {"evidence.communication.max_part_depth", 24},
    // mime.hpp MimeParseLimits
    {"evidence.mime.max_message_bytes", 8 * 1024 * 1024},
    {"evidence.mime.max_parts", 256},
    {"evidence.mime.max_depth", 24},
    {"evidence.mime.max_decoded_bytes", 8 * 1024 * 1024},
    {"evidence.mime.max_headers", 4096},
    {"evidence.mime.max_recipients", 1024},
    // subscription.hpp SubscriptionLimits
    {"evidence.subscription.max_subscriptions", 256},
    {"evidence.subscription.max_batch_occurrences", 4096},
    {"evidence.subscription.max_batch_gaps", 256},
    {"evidence.subscription.max_references_per_occurrence", 64},
    {"evidence.subscription.max_string_bytes", 4096},
    {"evidence.subscription.max_metadata_bytes", 1024 * 1024},
    {"evidence.subscription.max_evidence_records", 100000},
    // workflow.hpp WorkflowLimits
    {"evidence.workflow.max_steps", 128},
    {"evidence.workflow.max_dependencies", 512},
    {"evidence.workflow.max_inputs", 1024},
    {"evidence.workflow.max_transitions", 10000},
    {"evidence.workflow.max_metadata_bytes", 65536},
    {"evidence.workflow.max_evidence_records", 10000},
    // fediverse_transport.hpp (limits) and its connect cap, min(timeout, 3000L)
    {"evidence.fediverse.max_pages", 16},
    {"evidence.fediverse.timeout_ms", 5000},
    {"evidence.fediverse.max_header_bytes", 64 * 1024},
    {"evidence.fediverse.connect_timeout_ms", 3000},
    // irc_transport.hpp IrcConnectionConfig, IrcHistoryRequest::limit,
    // irc_read_job.hpp
    {"evidence.irc.max_line_bytes", 8192},
    {"evidence.irc.max_tag_bytes", 4096},
    {"evidence.irc.max_batch_depth", 16},
    {"evidence.irc.max_events", 4096},
    {"evidence.irc.max_read_targets", 256},
    {"evidence.irc.max_pending_reads", 64},
    {"evidence.irc.max_pending_records", 4096},
    {"evidence.irc.max_pending_bytes", 1024 * 1024},
    {"evidence.irc.timeout_ms", 10000},
    {"evidence.irc.max_history_messages", 1000},
    {"evidence.irc.max_read_messages", 100},
    // mail_transport.hpp ImapReadRequest, mail_transport.cpp
    // maxImapControlBytes
    {"evidence.imap.max_messages", 100},
    {"evidence.imap.max_message_bytes", 1024 * 1024},
    {"evidence.imap.max_total_bytes", 8 * 1024 * 1024},
    {"evidence.imap.timeout_ms", 15000},
    {"evidence.imap.max_control_bytes", 1024 * 1024},
    // smtp_transport.cpp and mail_transport.hpp SmtpSubmissionProfile;
    // maxDraftBytes 32 MiB and maxSerializedBytes 32 MiB are one row, as are
    // the two 1024 recipient caps
    {"evidence.smtp.timeout_ms", 30000},
    {"evidence.smtp.max_message_bytes", 32 * 1024 * 1024},
    {"evidence.smtp.max_recipients", 1024},
    {"evidence.smtp.max_address_bytes", 4096},
    // mail_draft.cpp
    {"evidence.mail_draft.max_field_bytes", 1024 * 1024},
    {"evidence.mail_draft.max_references", 256},
    {"evidence.mail_draft.max_attachments", 256},
    // min(request timeout, 15000) in both mail_transport.cpp and
    // smtp_transport.cpp
    {"evidence.mail.connect_timeout_ms", 15000},
    // query_composition.hpp
    {"evidence.query.max_scan_records", 100000},
    {"evidence.query.max_retained_records", 10000},
    {"evidence.query.max_metadata_bytes", 1024 * 1024},
    {"evidence.query.max_scan_bytes", 8 * 1024 * 1024},
    {"evidence.query.max_join_input_rows", 10000},
    {"evidence.query.max_join_key_bytes", 1024 * 1024},
    {"evidence.query.max_join_output_pairs", 1000},
    {"evidence.query.max_join_work", 1000000},
    // window_composition.hpp
    {"evidence.window.max_input_occurrences", 10000},
    {"evidence.window.max_source_gaps", 1000},
    {"evidence.window.max_source_gap_bytes", 1024 * 1024},
    {"evidence.window.max_key_bytes", 1024 * 1024},
    {"evidence.window.max_output_occurrences", 1000},
    {"evidence.window.max_work", 1000000},
    {"evidence.window.max_scan_records", 100000},
    {"evidence.window.max_scan_bytes", 8 * 1024 * 1024},
    {"evidence.window.max_retained_records", 10000},
    {"evidence.window.max_metadata_bytes", 1024 * 1024},
    // sql_patch.cpp busy(): priorAttempts >= 1000; evidence_case.cpp;
    // evidence_controller.cpp minutes(15)
    {"evidence.sql_patch.max_busy_retries", 1000},
    {"evidence.case.max_reference_dimensions", 4096},
    {"evidence.credential.max_lease_ms", 15 * 60 * 1000},
    // L7: written by hand from the code before L7 (git show limits-int:<file>).
    // session_container.cpp kMaxDecompressedSize, kMaxPackageFileSize
    {"store.session_container.max_decompressed_bytes", 256LL * 1024 * 1024},
    {"store.session_container.max_package_bytes", 256LL * 1024 * 1024},
    // resolver.hpp VerifiedPieceCache::defaultBudgetBytes
    {"store.piece_cache.max_bytes", 4LL * 1024 * 1024},
    // lmdb_cache.hpp map_size_bytes
    {"store.lmdb_cache.map_bytes", 1LL << 30},
    // publication_inbox.hpp/.cpp
    {"publication.inbox.max_manifest_bytes", 16LL * 1024 * 1024},
    {"publication.inbox.max_dependency_bytes", 1LL << 30},
    {"publication.inbox.max_dependencies", 4096},
    {"publication.inbox.max_piece_bytes", 16LL * 1024 * 1024},
    {"publication.inbox.timeout_ms", 60000},
    // publication_outbox.hpp/.cpp
    {"publication.outbox.retry_interval_ms", 2000},
    {"publication.outbox.name_refresh_ms", 5000},
    {"publication.outbox.catalog_retry_ms", 2000},
    // publication_discovery.hpp/.cpp
    {"publication.discovery.max_requests", 128},
    {"publication.discovery.timeout_ms", 30000},
    {"publication.discovery.max_catalogs", 64},
    // publication_subscriptions.hpp, link_package_exchange.hpp
    {"publication.subscription.max_subscriptions", 128},
    {"publication.subscription.max_notices", 128},
    {"publication.subscription.retry_interval_ms", 5000},
    {"publication.link_exchange.max_requests", 128},
    {"publication.link_exchange.retry_interval_ms", 2000},
    // swarm.cpp, swarm.hpp, bencode.cpp
    {"swarm.session.max_connections", 128},
    {"swarm.session.max_remembered_peers", 128},
    {"swarm.session.max_publication_topics", 128},
    {"swarm.session.publication_topic_connections", 16},
    {"swarm.session.dht_packets_per_second", 5},
    {"swarm.peer.max_reconnect_failures", 31},
    {"swarm.peer.reconnect_min_seconds", 1},
    {"swarm.peer.connect_retry_ms", 250},
    {"swarm.rendezvous.early_window_ms", 30000},
    {"swarm.rendezvous.early_interval_ms", 2000},
    {"swarm.rendezvous.steady_interval_ms", 60000},
    {"swarm.rendezvous.mutable_name_retry_ms", 2000},
    {"swarm.wait.read_timeout_ms", 30000},
    {"swarm.wait.metadata_timeout_ms", 60000},
    {"swarm.bencode.max_depth", 128},
    // identity_validation.hpp mint, identity_network_controller.cpp
    {"identity.hashcash.max_mint_iterations", 10'000'000},
    {"identity.actor_queue.max_messages", 1024},
    {"identity.actor_queue.max_per_peer", 128},
    {"identity.actor_queue.max_per_tick", 16},
    // transductive_view.hpp, overlay.hpp, link_discovery.hpp,
    // link_navigation.hpp, anchor_lanes.hpp, shallow_alignment.cpp,
    // collaborator_overlay.cpp
    {"view.transductive.max_steps", 100000},
    {"view.transductive.max_steps_per_rank", 100000},
    {"link.overlay.max_public_overlays", 10},
    {"link.discovery.max_public_packages", 10},
    {"link.navigation.max_dismissed", 5},
    {"link.margin.max_lanes", 4},
    {"link.alignment.max_candidates", 129},
    {"ui.collaborator.max_visible", 16},
    {"ui.collaborator.lifetime_ms", 15000},
    // reader_link_packages.cpp maximumChoices, maximumEnabledMembers, the
    // 64 * 1024 file size; vortex_host.hpp maxSolutions = 50;
    // vortex_host.cpp PromotionBudget maxOps = 1000; vagent/main.cpp and
    // vagent-runtime/main.cpp kDefaultTurns; publication_discovery.cpp keys
    {"link.reader.max_choices", 128},
    {"link.reader.max_enabled_members", 4096},
    {"link.reader.max_preferences_bytes", 64 * 1024},
    {"ui.query.max_solutions", 50},
    {"ui.duplicate.max_promote_ops", 1000},
    {"vagent.run.default_turns", 100000},
    {"publication.discovery.max_link_keys", 64},
};

/// The default `system://settings` store, with @p edits applied.
std::unique_ptr<xanadu::Store> settingsStore(
    const std::vector<std::pair<std::string, xanadu::CellValue>> &edits = {},
    std::shared_ptr<xanadu::UserPermascroll> permascroll = nullptr) {
  auto owned = std::make_unique<xanadu::Store>(std::move(permascroll));
  owned->setSystem(true);
  xanadu::initializeSystemStore(*owned, xanadu::SystemDocKind::Settings);
  auto head = owned->primaryCurrentVersion();
  for (const auto &[key, value] : edits) {
    head = xanadu::setSetting(*owned, head, key, value);
  }
  owned->repointCurrentVersion(head);
  return owned;
}

/// The default settings store with @p edits written straight into the value
/// cells, past the editor's range check: what a hand-edited store holds.
std::unique_ptr<xanadu::Store> handEditedSettingsStore(
    const std::vector<std::pair<std::string, std::int64_t>> &edits) {
  auto owned = settingsStore();
  auto head  = owned->primaryCurrentVersion();
  // Cell ids survive a scalar edit, so one read of the model finds every row.
  const auto model = xanadu::SystemStoreModel::fromStore(*owned, head);
  for (const auto &[key, value] : edits) {
    const auto entry = model.find(key);
    EXPECT_TRUE(entry && entry->value.valueCells.size() == 1) << key;
    if (!entry || entry->value.valueCells.size() != 1) continue;
    head = owned->setScalar(head, entry->value.valueCells.front(), value);
  }
  owned->repointCurrentVersion(head);
  return owned;
}

std::vector<xanadu::SettingSpec> seeded() {
  return xanadu::defaultSettingSpecs(xanadu::SystemDocKind::Settings);
}

const xanadu::SettingSpec *specNamed(const std::vector<xanadu::SettingSpec> &s,
                                     const std::string_view key) {
  const auto it =
      std::ranges::find(s, std::string{key}, &xanadu::SettingSpec::name);
  return it == s.end() ? nullptr : &*it;
}

// -- the migrated rows ------------------------------------------------------

TEST(LimitsRegistryTest, EveryMigratedRowIsSeededWithItsOldDefaultAndKey) {
  const auto specs = seeded();
  for (const auto &[key, fallback] : kMigrated) {
    const auto *const spec = specNamed(specs, key);
    ASSERT_NE(spec, nullptr) << key;
    ASSERT_EQ(spec->schemas.size(), 1U) << key;
    EXPECT_EQ(spec->schemas.front().expectedTypes,
              std::vector<std::string>{"integer"})
        << key;
    ASSERT_EQ(spec->schemas.front().defaultValues.size(), 1U) << key;
    EXPECT_EQ(spec->schemas.front().defaultValues.front(),
              xanadu::CellValue{fallback})
        << key;
    // The notes are in the `Role: ... (unit: ...)` form, so a user reading the
    // row learns what it bounds and in what unit.
    EXPECT_THAT(spec->notes, StartsWith("Role: ")) << key;
    EXPECT_THAT(spec->notes, HasSubstr("(unit: ")) << key;
  }
}

TEST(LimitsRegistryTest, TheRegistryHoldsExactlyTheMigratedRows) {
  // The `mesh.` rows are card L5's and are counted in mesh_limits_test.cpp.
  // The real rows are listed exactly in real_rows_test.cpp.
  const auto migrated = [](const auto &entry) {
    return !entry.key.starts_with("mesh.") && !entry.real;
  };
  EXPECT_EQ(std::ranges::count_if(xanadu::limitRegistry(), migrated),
            static_cast<std::ptrdiff_t>(std::size(kMigrated)));
  for (const auto &entry : xanadu::limitRegistry()) {
    if (!migrated(entry)) continue;
    EXPECT_TRUE(std::ranges::any_of(kMigrated, [&](const Seeded &row) {
      return row.key == entry.key;
    })) << entry.key;
  }
}

TEST(LimitsRegistryTest, ARenamedRowLeavesNoRowUnderItsOldKey) {
  const auto specs = seeded();
  for (const std::string_view old :
       {"vortex.logic_max_cycles", "vortex.cycle_budget",
        "vortex.gc_interval_frames"}) {
    EXPECT_EQ(specNamed(specs, old), nullptr) << old;
    EXPECT_FALSE(xanadu::findLimit(old)) << old;
  }
}

TEST(LimitsRegistryTest, AnEngineLimitsHoldsTheCompiledDefaults) {
  const xanadu::EngineLimits defaults;
  for (const auto &[key, fallback] : kMigrated) {
    EXPECT_EQ(defaults.value(key), std::optional{fallback}) << key;
  }
  // A store seeded with no edits yields them too, and refuses nothing.
  const auto loaded = xanadu::EngineLimits::load(
      xanadu::SystemStoreModel::fromStore(*settingsStore()));
  EXPECT_EQ(loaded.limits, defaults);
  EXPECT_TRUE(loaded.refused.empty());
}

// -- reading ----------------------------------------------------------------

TEST(LimitsRegistryTest, FromStoreReadsAnEditedValue) {
  const auto store  = settingsStore({
      {"vortex.frame.max_depth", std::int64_t{600}},
      {"vql.shape.max_depth", std::int64_t{7}},
      {"vortex.logic.max_cycles", std::int64_t{10}},
      {"vortex.scheduler.cycle_budget", std::int64_t{500}},
      {"vagent.executor.journal_size", std::int64_t{9}},
      {"vortex.call.max_cycles", std::int64_t{7}},
  });
  const auto limits = xanadu::EngineLimits::fromStore(*store);
  EXPECT_EQ(limits.frame.maxDepth, 600U);
  EXPECT_EQ(limits.shape.maxDepth, 7U);
  EXPECT_EQ(limits.logic.maxCycles, 10U);
  EXPECT_EQ(limits.scheduler.cycleBudget, 500U);
  EXPECT_EQ(limits.vagent.executor.journalSize, 9U);
  EXPECT_EQ(limits.abi.callMaxCycles, 7U);
  // The rest are untouched.
  EXPECT_EQ(limits.shape.maxRules, zigzag::vortex::defaultShapeMaxRules);
}

TEST(LimitsRegistryTest,
     AValueOutsideTheRowsRangeKeepsTheDefaultAndIsReported) {
  const auto store = handEditedSettingsStore({
      {"vortex.frame.max_depth", 0},
      {"vql.path.max_steps", -5},
      {"vortex.abi.max_handles", 5'000'000'000}, // > uint32
      {"vagent.executor.max_live_cells", 0},     // 0 is this row's "off"
  });
  const auto loaded =
      xanadu::EngineLimits::load(xanadu::SystemStoreModel::fromStore(*store));
  const xanadu::EngineLimits defaults;
  EXPECT_EQ(loaded.limits.frame, defaults.frame);
  EXPECT_EQ(loaded.limits.shape, defaults.shape);
  EXPECT_EQ(loaded.limits.abi, defaults.abi);
  EXPECT_EQ(loaded.limits.vagent.executor.maxLiveCells, 0U);
  std::vector<std::string> keys;
  for (const auto &refusal : loaded.refused) keys.push_back(refusal.key);
  std::ranges::sort(keys);
  EXPECT_EQ(keys, (std::vector<std::string>{"vortex.abi.max_handles",
                                            "vortex.frame.max_depth",
                                            "vql.path.max_steps"}));
}

// -- ranges in the schema (card L0b) ----------------------------------------

/// The bounds of the first alternative's first type of @p key, read back from
/// the store's own cells.
std::optional<xanadu::IntegerBounds> boundsInStore(const xanadu::Store &store,
                                                   const std::string_view key) {
  const auto model = xanadu::SystemStoreModel::fromStore(store);
  const auto entry = model.find(key);
  if (!entry || entry->schema.alternatives.size() != 1 ||
      entry->schema.alternatives.front().bounds.size() != 1) {
    return std::nullopt;
  }
  return entry->schema.alternatives.front().bounds.front();
}

TEST(LimitsRangeTest, EveryRowsSchemaCarriesTheRegistrysBoundsInTheStore) {
  const auto store = settingsStore();
  const auto specs = seeded();
  for (const auto &row : xanadu::limitRegistry()) {
    if (row.real) continue; // real_rows_test.cpp
    const xanadu::IntegerBounds expected{.min = row.min, .max = row.max};
    const auto *const spec = specNamed(specs, row.key);
    ASSERT_NE(spec, nullptr) << row.key;
    ASSERT_EQ(spec->schemas.size(), 1U) << row.key;
    ASSERT_EQ(spec->schemas.front().bounds.size(), 1U) << row.key;
    EXPECT_EQ(spec->schemas.front().bounds.front(), expected) << row.key;
    EXPECT_EQ(boundsInStore(*store, row.key), expected) << row.key;
  }
}

TEST(LimitsRangeTest, TheEditorRefusesBelowMinAndAboveMaxAndAcceptsTheEdges) {
  auto store = settingsStore();
  auto head  = store->primaryCurrentVersion();
  for (const auto &row : xanadu::limitRegistry()) {
    if (row.real) continue; // real_rows_test.cpp
    if (row.min > std::numeric_limits<std::int64_t>::min()) {
      try {
        xanadu::setSetting(*store, head, row.key,
                           xanadu::CellValue{row.min - 1});
        ADD_FAILURE() << row.key << " accepted " << row.min - 1;
      } catch (const std::invalid_argument &e) {
        EXPECT_THAT(e.what(), HasSubstr(row.key)) << row.key;
        EXPECT_THAT(e.what(), HasSubstr("below the minimum")) << row.key;
      }
    }
    if (row.max < std::numeric_limits<std::int64_t>::max()) {
      try {
        xanadu::setSetting(*store, head, row.key,
                           xanadu::CellValue{row.max + 1});
        ADD_FAILURE() << row.key << " accepted " << row.max + 1;
      } catch (const std::invalid_argument &e) {
        EXPECT_THAT(e.what(), HasSubstr("above the maximum")) << row.key;
      }
    }
    // The edges are values, and the store reads them back.
    for (const auto edge : {row.min, row.max}) {
      head = xanadu::setSetting(*store, head, row.key, xanadu::CellValue{edge});
      EXPECT_EQ(xanadu::SystemStoreModel::fromStore(*store, head)
                    .getInt64(row.key, -1),
                edge)
          << row.key;
    }
  }
}

TEST(LimitsRangeTest, ARefusedWriteLeavesTheStoreAsItWas) {
  auto store        = settingsStore();
  const auto before = store->primaryCurrentVersion();
  EXPECT_THROW(xanadu::setSetting(*store, before, "vortex.frame.max_depth",
                                  xanadu::CellValue{std::int64_t{0}}),
               std::invalid_argument);
  EXPECT_EQ(store->primaryCurrentVersion(), before);
  EXPECT_EQ(xanadu::SystemStoreModel::fromStore(*store, before)
                .getInt64("vortex.frame.max_depth", -1),
            zigzag::vortex::defaultFrameMaxDepth);
}

TEST(LimitsRangeTest, EveryRowsNotesShowItsRange) {
  const auto store = settingsStore();
  const auto model = xanadu::SystemStoreModel::fromStore(*store);
  for (const auto &row : xanadu::limitRegistry()) {
    if (row.real) continue; // real_rows_test.cpp
    const auto expected = std::format("range: {} to {}", row.min, row.max);
    EXPECT_THAT(row.notes, HasSubstr(expected)) << row.key;
    const auto entry = model.find(row.key);
    ASSERT_TRUE(entry) << row.key;
    EXPECT_THAT(entry->notes, HasSubstr(expected)) << row.key;
    EXPECT_THAT(entry->notes, StartsWith("Role: ")) << row.key;
  }
}

TEST(LimitsRangeTest, TheReaderAndTheEditorAgreeOnEveryBound) {
  auto store = settingsStore();
  auto head  = store->primaryCurrentVersion();
  // Probe a value either side of each edge and on it.
  constexpr std::size_t kProbes = 4;
  const auto probeOf =
      [](const auto &row,
         const std::size_t slot) -> std::optional<std::int64_t> {
    const std::int64_t probes[kProbes]{row.min - 1, row.min, row.max,
                                       row.max + 1};
    const bool wraps = (slot == 0 && row.min == INT64_MIN) ||
                       (slot == 3 && row.max == INT64_MAX);
    if (wraps) return std::nullopt;
    return probes[slot];
  };
  const auto isInRange = [](const auto &row, const std::int64_t probe) {
    return probe >= row.min && probe <= row.max;
  };
  for (const auto &row : xanadu::limitRegistry()) {
    if (row.real) continue; // real_rows_test.cpp
    for (std::size_t slot = 0; slot < kProbes; ++slot) {
      const auto probe = probeOf(row, slot);
      if (!probe) continue;
      bool editorAccepts = true;
      try {
        (void)xanadu::setSetting(*store, head, row.key,
                                 xanadu::CellValue{*probe});
      } catch (const std::invalid_argument &) {
        editorAccepts = false;
      }
      EXPECT_EQ(editorAccepts, isInRange(row, *probe))
          << row.key << " " << *probe;
    }
  }
  // The reader, given the same values in a hand-edited store: one store per
  // probe slot holds every row's probe, and the refusals name the rows.
  for (std::size_t slot = 0; slot < kProbes; ++slot) {
    std::vector<std::pair<std::string, std::int64_t>> edits;
    for (const auto &row : xanadu::limitRegistry())
      if (const auto probe = row.real ? std::nullopt : probeOf(row, slot))
        edits.emplace_back(std::string{row.key}, *probe);
    const auto hand = handEditedSettingsStore(edits);
    const auto loaded =
        xanadu::EngineLimits::load(xanadu::SystemStoreModel::fromStore(*hand));
    std::set<std::string> refused;
    for (const auto &refusal : loaded.refused) refused.insert(refusal.key);
    for (const auto &row : xanadu::limitRegistry()) {
      if (row.real) continue;
      const auto probe = probeOf(row, slot);
      if (!probe) continue;
      EXPECT_EQ(!refused.contains(std::string{row.key}), isInRange(row, *probe))
          << row.key << " " << *probe;
    }
  }
}

// -- the per-row override (R4) ----------------------------------------------

TEST(LimitsRegistryTest, SetOverridesOneRowUnderTheRowsOwnRange) {
  xanadu::EngineLimits limits;
  ASSERT_TRUE(limits.set("vql.path.max_steps", 3));
  EXPECT_EQ(limits.shape.maxPathSteps, 3U);
  EXPECT_EQ(limits.value("vql.path.max_steps"), std::optional<std::int64_t>{3});

  const auto zero = limits.set("vql.path.max_steps", 0);
  ASSERT_FALSE(zero);
  EXPECT_EQ(zero.error().key, "vql.path.max_steps");
  const auto wide = limits.set("vortex.abi.max_handles", 1LL << 40);
  ASSERT_FALSE(wide);
  EXPECT_THAT(wide.error().reason, HasSubstr("outside"));
  const auto unknown = limits.set("vql.no.such_row", 1);
  ASSERT_FALSE(unknown);
  EXPECT_THAT(unknown.error().reason, HasSubstr("no such limit"));
  EXPECT_EQ(limits.shape.maxPathSteps, 3U) << "a refusal changes nothing";
}

// -- live re-application ----------------------------------------------------

TEST(LimitsRegistryTest, AnEditedRowReachesEveryContextAndTheEngineLive) {
  zigzag::Manifold base;
  zigzag::vortex::VortexHost host(&base);
  auto &earlyWorker = host.makeWorkerContext();
  EXPECT_EQ(earlyWorker.vm.frameLimits().maxDepth,
            zigzag::vortex::defaultFrameMaxDepth);

  const auto store = settingsStore({
      {"vortex.frame.max_depth", std::int64_t{42}},
      {"vortex.logic.max_cycles", std::int64_t{1234}},
      {"vortex.goal.max_iterations", std::int64_t{3}},
      {"vql.shape.max_rules", std::int64_t{11}},
  });
  host.loadConfigFromStore(*store); // what xuzz's settings observer calls

  // The primary context, a worker made BEFORE the edit, one made after, and
  // the VQL engine all hold the new values: one apply path, nothing per-site.
  const auto lateWorkerIndex = host.workerContextCount();
  auto &lateWorker           = host.makeWorkerContext();
  EXPECT_EQ(host.workerContextCount(), lateWorkerIndex + 1);
  for (const zigzag::vortex::WorkerContext *context :
       {&host.primaryContext(), &earlyWorker, &lateWorker}) {
    EXPECT_EQ(context->vm.frameLimits().maxDepth, 42U);
    EXPECT_EQ(context->stdlib.logicCycleBudget(), 1234U);
    EXPECT_EQ(context->stdlib.goalIterationBound(), 3U);
  }
  EXPECT_EQ(host.vqlEngine().shapeLimits().maxRules, 11U);

  // And back: a second edit is live as well, not a one-shot.
  host.loadConfigFromStore(*settingsStore());
  EXPECT_EQ(earlyWorker.vm.frameLimits().maxDepth,
            zigzag::vortex::defaultFrameMaxDepth);
  EXPECT_EQ(host.vqlEngine().shapeLimits(), zigzag::vortex::ShapeLimits{});
}

TEST(LimitsRegistryTest, TheHostKeepsNoSecondCopyOfALimit) {
  // A config is its limits plus the host's own non-limit tunables: setting a
  // limit on `config.limits` is the only way to move one, and it reaches the
  // primary context, a worker and the engine through the one apply.
  zigzag::Manifold base;
  zigzag::vortex::VortexHost host(&base);
  auto config                   = host.config();
  config.limits.frame.maxDepth  = 9;
  config.limits.logic.maxCycles = 77;
  config.limits.shape.maxDepth  = 5;
  host.setConfig(config);
  auto &worker = host.makeWorkerContext();
  EXPECT_EQ(host.vm().frameLimits().maxDepth, 9U);
  EXPECT_EQ(worker.vm.frameLimits().maxDepth, 9U);
  EXPECT_EQ(worker.stdlib.logicCycleBudget(), 77U);
  EXPECT_EQ(host.stdlib().logicCycleBudget(), 77U);
  EXPECT_EQ(host.vqlEngine().shapeLimits().maxDepth, 5U);
}

TEST(LimitsRegistryTest, TheSchedulerRowsAreReadAndRefuseANonPositiveValue) {
  const auto taken = zigzag::vortex::VortexHostConfig::fromStore(*settingsStore(
      {{"vortex.scheduler.cycle_budget", std::int64_t{500}},
       {"vortex.scheduler.gc_interval_frames", std::int64_t{20}}}));
  EXPECT_EQ(taken.limits.scheduler.cycleBudget, 500U);
  EXPECT_EQ(taken.limits.scheduler.gcIntervalFrames, 20U);
  // These two used to wrap a negative value through size_t.
  const auto refused = zigzag::vortex::VortexHostConfig::fromStore(
      *handEditedSettingsStore({{"vortex.scheduler.cycle_budget", -1},
                                {"vortex.scheduler.gc_interval_frames", 0}}));
  EXPECT_EQ(refused.limits.scheduler, xanadu::SchedulerLimits{});
}

// -- the read-only settings store -------------------------------------------

/// A scratch directory removed on exit.
struct Scratch {
  fs::path path =
      fs::temp_directory_path() / ("limits-test-" + std::to_string(::getpid()) +
                                   "-" + std::to_string(counter()++));
  Scratch() { fs::create_directories(path); }
  ~Scratch() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
  static int &counter() {
    static int n = 0;
    return n;
  }
};

struct FileState {
  std::string bytes;
  fs::file_time_type mtime;
  bool operator==(const FileState &) const = default;
};

std::vector<std::pair<std::string, FileState>> snapshotOf(const fs::path &dir) {
  std::vector<std::pair<std::string, FileState>> files;
  for (const auto &entry : fs::recursive_directory_iterator(dir)) {
    if (!entry.is_regular_file()) continue;
    std::ifstream in(entry.path(), std::ios::binary);
    files.push_back({entry.path().filename().string(),
                     {std::string{std::istreambuf_iterator<char>(in), {}},
                      entry.last_write_time()}});
  }
  std::ranges::sort(files, {}, &decltype(files)::value_type::first);
  return files;
}

/// The author's permascroll at @p dir, as one process holds it. A second one
/// over the same directory is what another program sees.
std::shared_ptr<xanadu::UserPermascroll> permascrollAt(const fs::path &dir) {
  xanadu::UserPermascroll::Config config;
  config.storageDir = dir;
  return std::make_shared<xanadu::UserPermascroll>(std::move(config));
}

/// The settings store as it was written before ranges: every row there, with
/// no bounds cells and no range text, and the user's values @p edits.
std::unique_ptr<xanadu::Store> storeWithoutBounds(
    const std::shared_ptr<xanadu::UserPermascroll> &permascroll,
    const std::vector<std::pair<std::string, std::int64_t>> &edits = {}) {
  auto old = std::make_unique<xanadu::Store>(permascroll);
  old->setSystem(true);
  auto version = xanadu::initializeSystemStoreGenesis(
      *old, xanadu::SystemDocKind::Settings);
  for (auto spec : seeded()) {
    for (auto &shape : spec.schemas) shape.bounds.clear();
    if (const auto at = spec.notes.rfind("; range: ");
        at != std::string::npos) {
      spec.notes.resize(at);
    }
    version = xanadu::ensureSetting(*old, version, spec);
  }
  for (const auto &[key, value] : edits) {
    const auto model = xanadu::SystemStoreModel::fromStore(*old, version);
    const auto entry = model.find(key);
    EXPECT_TRUE(entry && entry->value.valueCells.size() == 1) << key;
    if (entry && entry->value.valueCells.size() == 1) {
      version = old->setScalar(version, entry->value.valueCells.front(), value);
    }
  }
  old->repointCurrentVersion(version);
  return old;
}

TEST(SettingsRangeStartTest, AStoreWithoutBoundsGetsThemAndKeepsEveryValue) {
  auto old = storeWithoutBounds(
      nullptr, {{"vortex.frame.max_depth", 600}, {"vql.path.max_steps", 7}});
  ASSERT_EQ(boundsInStore(*old, "vql.path.max_steps"),
            (xanadu::IntegerBounds{}));
  const auto before = xanadu::SystemStoreModel::fromStore(*old);
  const auto head   = xanadu::ensureAllSettings(
      *old, old->primaryCurrentVersion(), xanadu::SystemDocKind::Settings);
  old->repointCurrentVersion(head);
  for (const auto &row : xanadu::limitRegistry()) {
    if (row.real) continue; // real_rows_test.cpp
    EXPECT_EQ(boundsInStore(*old, row.key),
              (xanadu::IntegerBounds{.min = row.min, .max = row.max}))
        << row.key;
  }
  const auto after = xanadu::SystemStoreModel::fromStore(*old);
  EXPECT_TRUE(after.isValid());
  for (const auto &entry : before.settings()) {
    EXPECT_EQ(after.getValues(entry.name), before.getValues(entry.name))
        << entry.name;
  }
  EXPECT_EQ(after.getInt64("vortex.frame.max_depth"), 600);
  for (const auto &row : xanadu::limitRegistry()) {
    if (row.real) continue;
    EXPECT_THAT(after.find(row.key)->notes,
                HasSubstr(std::format("range: {} to {}", row.min, row.max)))
        << row.key;
  }
  // The editor now refuses what the bounds refuse.
  EXPECT_THROW(xanadu::setSetting(*old, head, "vql.path.max_steps",
                                  xanadu::CellValue{std::int64_t{0}}),
               std::invalid_argument);
  // A second start changes nothing.
  EXPECT_EQ(
      xanadu::ensureAllSettings(*old, head, xanadu::SystemDocKind::Settings),
      head);
}

TEST(SettingsRangeStartTest, ARegistryRangeChangeReachesAnAlreadySeededRow) {
  auto store     = settingsStore({{"vql.path.max_steps", std::int64_t{9}}});
  auto head      = store->primaryCurrentVersion();
  auto spec      = *specNamed(seeded(), "vql.path.max_steps");
  const auto row = xanadu::findLimit("vql.path.max_steps")->get();
  // The registry now says 5 to 50.
  spec.schemas.front().bounds = {{.min = 5, .max = 50}};
  spec.notes.resize(spec.notes.rfind("; range: "));
  spec.notes += "; range: 5 to 50";
  head = xanadu::ensureSetting(*store, head, spec);
  store->repointCurrentVersion(head);
  EXPECT_EQ(boundsInStore(*store, row.key),
            (xanadu::IntegerBounds{.min = 5, .max = 50}));
  const auto model = xanadu::SystemStoreModel::fromStore(*store);
  EXPECT_THAT(model.find(row.key)->notes, HasSubstr("; range: 5 to 50"));
  EXPECT_THAT(model.find(row.key)->notes, StartsWith("Role: "));
  EXPECT_EQ(model.getInt64(row.key), 9) << "the user's value is untouched";
  EXPECT_THROW(xanadu::setSetting(*store, head, row.key,
                                  xanadu::CellValue{std::int64_t{4}}),
               std::invalid_argument);
}

TEST(SettingsRangeStartTest, AStoredValueOutsideTheRefreshedRangeStaysStored) {
  auto store = handEditedSettingsStore({{"vortex.frame.max_depth", 0}});
  auto head  = xanadu::ensureAllSettings(*store, store->primaryCurrentVersion(),
                                         xanadu::SystemDocKind::Settings);
  store->repointCurrentVersion(head);
  const auto model = xanadu::SystemStoreModel::fromStore(*store);
  EXPECT_EQ(model.getInt64("vortex.frame.max_depth", -1), 0);
  const auto loaded = xanadu::EngineLimits::load(model);
  ASSERT_EQ(loaded.refused.size(), 1U);
  EXPECT_EQ(loaded.refused.front().key, "vortex.frame.max_depth");
  EXPECT_EQ(loaded.limits.frame, xanadu::EngineLimits{}.frame);
}

TEST(SettingsStoreReaderTest, ADirectoryWithNoStoreIsAbsentAndStaysUntouched) {
  Scratch scratch;
  const auto missing = scratch.path / "never-made";
  const auto absent  = xanadu::readSettingsStore(missing, nullptr);
  ASSERT_FALSE(absent);
  EXPECT_TRUE(
      std::holds_alternative<xanadu::SettingsStoreAbsent>(absent.error()));
  EXPECT_FALSE(fs::exists(missing)) << "the reader creates nothing";

  const auto empty = xanadu::readSettingsStore(scratch.path, nullptr);
  ASSERT_FALSE(empty);
  EXPECT_TRUE(
      std::holds_alternative<xanadu::SettingsStoreAbsent>(empty.error()));
  EXPECT_TRUE(fs::is_empty(scratch.path));
}

TEST(SettingsStoreReaderTest, ASavedStoreReadsBackAndIsLeftByteForByte) {
  Scratch scratch;
  const auto store = scratch.path / "settings";
  {
    const auto written =
        settingsStore({{"vortex.frame.max_depth", std::int64_t{600}},
                       {"vql.shape.max_rules", std::int64_t{99}}},
                      permascrollAt(scratch.path / "permascroll"));
    written->save(store.string());
  }
  // The settings store, and the permascroll's primedia the names live in. The
  // permascroll's LMDB cache files are its own bookkeeping, taken by any
  // opener, and are not the user's data.
  const auto before = snapshotOf(store);
  const auto scroll = snapshotOf(scratch.path / "permascroll" / "segments");
  std::ifstream primedia(scratch.path / "permascroll" / "active.primedia",
                         std::ios::binary);
  const std::string primediaBefore{std::istreambuf_iterator<char>(primedia),
                                   {}};
  ASSERT_FALSE(before.empty());

  {
    const auto opened = xanadu::readSettingsStore(
        store, permascrollAt(scratch.path / "permascroll"));
    ASSERT_TRUE(opened) << "a saved settings store opens";
    const auto limits = xanadu::EngineLimits::fromStore(**opened);
    EXPECT_EQ(limits.frame.maxDepth, 600U);
    EXPECT_EQ(limits.shape.maxRules, 99U);
  }
  EXPECT_EQ(snapshotOf(store), before)
      << "no file created, moved, written or touched";
  EXPECT_EQ(snapshotOf(scratch.path / "permascroll" / "segments"), scroll);
  std::ifstream after(scratch.path / "permascroll" / "active.primedia",
                      std::ios::binary);
  const std::string primediaAfter{std::istreambuf_iterator<char>(after), {}};
  EXPECT_EQ(primediaAfter, primediaBefore);
}

TEST(SettingsStoreReaderTest, AnUnreadableStoreIsRefusedAndNotMovedAside) {
  Scratch scratch;
  {
    std::ofstream(scratch.path / "ops.nodes", std::ios::binary)
        << "this is not an operations segment";
  }
  const auto before  = snapshotOf(scratch.path);
  const auto refused = xanadu::readSettingsStore(scratch.path, nullptr);
  ASSERT_FALSE(refused);
  EXPECT_TRUE(
      std::holds_alternative<xanadu::SettingsStoreUnreadable>(refused.error()));
  EXPECT_EQ(snapshotOf(scratch.path), before);
  EXPECT_FALSE(fs::exists(scratch.path.string() + ".unreadable"));
}

// A second process saves the store while this one reads it. `Store::save`
// truncates ops.nodes and rewrites it in place, so a read can land on a torn
// file; the reader must hand back a store whose values are one whole save's,
// never a half, and must never write to the files it reads.
TEST(SettingsStoreReaderTest, AReadRacingASaveSeesAWholeSaveAndWritesNothing) {
  Scratch scratch;
  const auto store    = scratch.path / "settings";
  const auto scrollAt = scratch.path / "permascroll";
  const auto writer   = permascrollAt(scrollAt);
  auto written        = settingsStore({}, writer);
  written->save(store.string());

  constexpr int kSaves = 300;
  std::atomic<bool> done{false};
  std::thread saver([&] {
    auto head = written->primaryCurrentVersion();
    for (int i = 1; i <= kSaves; ++i) {
      head = xanadu::setSetting(*written, head, "vql.shape.max_rules",
                                std::int64_t{1000 + i});
      written->repointCurrentVersion(head);
      written->save(store.string());
    }
    done = true;
  });

  const auto reader = permascrollAt(scrollAt);
  int reads = 0, torn = 0;
  std::int64_t lastSeen = 0;
  while (!done || reads < 100) {
    const auto opened = xanadu::readSettingsStore(store, reader);
    ++reads;
    if (!opened) {
      ++torn; // a refusal after every retry is allowed, a wrong value is not
      continue;
    }
    const auto rules = xanadu::EngineLimits::fromStore(**opened).shape.maxRules;
    const bool initial = rules == zigzag::vortex::defaultShapeMaxRules;
    ASSERT_TRUE(initial || (rules > 1000 && rules <= 1000 + kSaves))
        << "read " << rules << ", which no save wrote";
    const std::int64_t save =
        initial ? 0 : static_cast<std::int64_t>(rules) - 1000;
    ASSERT_GE(save, lastSeen) << "a later read went back to an earlier save";
    lastSeen = save;
  }
  saver.join();
  std::cerr << "[limits] " << reads << " reads during " << kSaves << " saves, "
            << torn << " refused after retries\n";
  // Once the writer is done the store reads cleanly and shows its last save.
  const auto final = xanadu::readSettingsStore(store, reader);
  ASSERT_TRUE(final);
  EXPECT_EQ(xanadu::EngineLimits::fromStore(**final).shape.maxRules,
            static_cast<std::size_t>(1000 + kSaves));
}

// Measurement for limits-as-settings.md §7: what opening the settings store
// costs a program, and what a live reload costs the UI thread. Prints; the
// assertion is a generous ceiling so a regression to something unusable fails.
/// Resident and virtual size of this process, in KiB, from /proc/self/status.
std::pair<long, long> memoryKiB() {
  std::ifstream status("/proc/self/status");
  long rss = 0, vm = 0;
  for (std::string line; std::getline(status, line);) {
    if (line.starts_with("VmRSS:")) rss = std::stol(line.substr(6));
    if (line.starts_with("VmSize:")) vm = std::stol(line.substr(7));
  }
  return {rss, vm};
}

TEST(SettingsStoreReaderTest, MeasureOpenCostAndReloadCost) {
  Scratch scratch;
  const auto store = scratch.path / "settings";
  // The seeded 34 rows plus enough to reach the 250 the design budgets for.
  constexpr int kBudgetedRows = 258;
  {
    auto written =
        settingsStore({}, permascrollAt(scratch.path / "permascroll"));
    auto head = written->primaryCurrentVersion();
    for (auto row = static_cast<int>(xanadu::limitRegistry().size());
         row < kBudgetedRows; ++row) {
      xanadu::SettingSpec spec;
      spec.name  = "test.limit.row_" + std::to_string(row);
      spec.notes = "Role: a stand-in row (unit: units)";
      spec.schemas.push_back({{"integer"}, {std::int64_t{row}}});
      head = xanadu::ensureSetting(*written, head, spec);
    }
    written->repointCurrentVersion(head);
    written->save(store.string());
  }
  const auto reader = permascrollAt(scratch.path / "permascroll");
  using clock       = std::chrono::steady_clock;
  const auto micros = [](const auto span) {
    return std::chrono::duration_cast<std::chrono::microseconds>(span).count();
  };
  constexpr int kRuns = 50;
  std::vector<long long> open, read;
  std::unique_ptr<xanadu::Store> held;
  const auto [rssBefore, vmBefore] = memoryKiB();
  for (int i = 0; i < kRuns; ++i) {
    const auto t0 = clock::now();
    auto opened   = xanadu::readSettingsStore(store, reader);
    const auto t1 = clock::now();
    ASSERT_TRUE(opened);
    const auto limits = xanadu::EngineLimits::fromStore(**opened);
    const auto t2     = clock::now();
    (void)limits;
    open.push_back(micros(t1 - t0));
    read.push_back(micros(t2 - t1));
    held = std::move(*opened);
  }
  const auto [rssAfter, vmAfter] = memoryKiB();
  // The reload a settings edit triggers: the registry read plus the apply,
  // over an already-open store.
  zigzag::Manifold base;
  zigzag::vortex::VortexHost host(&base);
  (void)host.makeWorkerContext();
  std::vector<long long> reload, configRead;
  for (int i = 0; i < kRuns; ++i) {
    const auto t0     = clock::now();
    const auto config = zigzag::vortex::VortexHostConfig::fromStore(*held);
    const auto t1     = clock::now();
    (void)config;
    host.loadConfigFromStore(*held);
    reload.push_back(micros(clock::now() - t1));
    configRead.push_back(micros(t1 - t0));
  }
  const auto median = [](std::vector<long long> v) {
    std::ranges::sort(v);
    return v[v.size() / 2];
  };
  std::error_code ec;
  std::cerr << "[limits] " << kBudgetedRows << "-row settings store: ops.nodes "
            << fs::file_size(store / "ops.nodes", ec) << " B, store.tables "
            << fs::file_size(store / "store.tables", ec) << " B\n"
            << "[limits] readSettingsStore median " << median(open)
            << " us (max " << *std::ranges::max_element(open)
            << " us); EngineLimits::fromStore median " << median(read)
            << " us; VortexHostConfig::fromStore median " << median(configRead)
            << " us; whole VortexHost::loadConfigFromStore median "
            << median(reload) << " us\n"
            << "[limits] RSS " << rssBefore << " -> " << rssAfter
            << " KiB, VmSize " << vmBefore << " -> " << vmAfter << " KiB over "
            << kRuns << " opens (one held)\n";
  EXPECT_LT(median(open), 500'000) << "opening the store must stay cheap";
}

} // namespace
