# UE Object Pool Subsystem

`UE Object Pool Subsystem` is an Unreal Engine plugin that provides a world-subsystem-based object pooling workflow for actors.

## Features

- world-level pool management through `UPoolSubsystem`
- reusable per-class pool managers via `UPoolManagerBase`
- actor lifecycle hooks through `IPoolableActor`
- immediate and throttled pool prewarming
- runtime pool creation by actor class
- optional decay and maximum inactive pool size
- network-aware pooled spawning support through a replication bridge

## Main Components

- `Core/PoolSubsystem` manages server and client pools per world
- `Objects/PoolManagerBase` handles acquire, release, prewarm, and decay logic
- `Interfaces/IPoolableActor` defines activation and return callbacks for pooled actors
- `Core/PoolReplicationBridge` forwards client spawn requests to the server

## Repository Layout

This repository contains a standalone Unreal Engine runtime plugin module named `ObjectPoolSubsystem`.
