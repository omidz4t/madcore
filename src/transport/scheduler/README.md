# Scheduler (`src/transport/scheduler/`)

## Philosophy

`transport/scheduler/` coordinates all long-running background IO tasks for an account (inbox fetch/IDLE loops, SMTP send queue loop, ephemeral deletion, periodic stats/keyupdate checks) with structured cancellation (`CancellationToken` + `TaskTracker`) and connectivity aggregation.

Keeping scheduling separate from protocol clients lets `Context` start, pause, resume, or stop IO cleanly during network changes, backup imports, or app lifecycle transitions.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | `SchedulerState`, `Scheduler`, `start_io`/`stop_io`, pause guards, and background loop runners |
| `connectivity.rs` | `ConnectivityStore`, connectivity state aggregation, and HTML connectivity status page |
