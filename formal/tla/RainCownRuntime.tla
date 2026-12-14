---- MODULE RainCownRuntime ----
EXTENDS Naturals

CONSTANTS Threads, Cowns, InitBal, TransferAmt

VARIABLES pc, owner, bal, version, snap1, snap2, waiters, waitMu, sleeping

vars == <<pc, owner, bal, version, snap1, snap2, waiters, waitMu, sleeping>>

Req1(t) ==
    IF t = 2 THEN 2
    ELSE IF t = 3 THEN 1
    ELSE 3

Req2(t) ==
    IF t = 2 THEN 1
    ELSE IF t = 3 THEN 2
    ELSE 2

First(t) ==
    IF Req1(t) <= Req2(t) THEN Req1(t)
    ELSE Req2(t)

Second(t) ==
    IF Req1(t) <= Req2(t) THEN Req2(t)
    ELSE Req1(t)

Src(t) ==
    IF t = 2 THEN 2
    ELSE IF t = 3 THEN 2
    ELSE 3

Dst(t) ==
    IF t = 2 THEN 1
    ELSE IF t = 3 THEN 1
    ELSE 2

Init ==
    /\ pc = [t \in Threads |-> IF t = 1 THEN "arm1_lock" ELSE "idle"]
    /\ owner = [c \in Cowns |-> 0]
    /\ bal = [c \in Cowns |-> InitBal]
    /\ version = [c \in Cowns |-> 0]
    /\ snap1 = 0
    /\ snap2 = 0
    /\ waiters = 0
    /\ waitMu = 0
    /\ sleeping = [t \in Threads |-> FALSE]

MutAcquireFirst(t) ==
    /\ t \in Threads \ {1}
    /\ pc[t] = "idle"
    /\ owner[First(t)] = 0
    /\ owner' = [owner EXCEPT ![First(t)] = t]
    /\ pc' = [pc EXCEPT ![t] = "lock1"]
    /\ UNCHANGED <<bal, version, snap1, snap2, waiters, waitMu, sleeping>>

MutAcquireSecondAndTransfer(t) ==
    /\ t \in Threads \ {1}
    /\ pc[t] = "lock1"
    /\ owner[Second(t)] = 0
    /\ owner' = [owner EXCEPT ![Second(t)] = t]
    /\ pc' = [pc EXCEPT ![t] = "lock2"]
    /\ bal' = IF bal[Src(t)] >= TransferAmt
              THEN [bal EXCEPT ![Src(t)] = @ - TransferAmt, ![Dst(t)] = @ + TransferAmt]
              ELSE bal
    /\ UNCHANGED <<version, snap1, snap2, waiters, waitMu, sleeping>>

MutBumpAndRelease(t) ==
    /\ t \in Threads \ {1}
    /\ pc[t] = "lock2"
    /\ version' = [version EXCEPT ![First(t)] = @ + 1, ![Second(t)] = @ + 1]
    /\ owner' = [owner EXCEPT ![Second(t)] = 0, ![First(t)] = 0]
    /\ pc' = [pc EXCEPT ![t] = "notify_check"]
    /\ UNCHANGED <<bal, snap1, snap2, waiters, waitMu, sleeping>>

MutNotifyCheck(t) ==
    /\ t \in Threads \ {1}
    /\ pc[t] = "notify_check"
    /\ IF waiters = 0
       THEN /\ pc' = [pc EXCEPT ![t] = "done"]
            /\ UNCHANGED <<owner, bal, version, snap1, snap2, waiters, waitMu, sleeping>>
       ELSE /\ waitMu = 0
            /\ waitMu' = t
            /\ pc' = [pc EXCEPT ![t] = "notify_broadcast"]
            /\ UNCHANGED <<owner, bal, version, snap1, snap2, waiters, sleeping>>

MutBroadcastAndUnlock(t) ==
    /\ t \in Threads \ {1}
    /\ pc[t] = "notify_broadcast"
    /\ waitMu = t
    /\ sleeping' = [u \in Threads |-> FALSE]
    /\ waitMu' = 0
    /\ pc' = [pc EXCEPT ![t] = "done"]
    /\ UNCHANGED <<owner, bal, version, snap1, snap2, waiters>>

WaiterArm1Lock ==
    /\ pc[1] = "arm1_lock"
    /\ owner[1] = 0
    /\ owner' = [owner EXCEPT ![1] = 1]
    /\ pc' = [pc EXCEPT ![1] = "arm1_check"]
    /\ UNCHANGED <<bal, version, snap1, snap2, waiters, waitMu, sleeping>>

WaiterArm1Check ==
    /\ pc[1] = "arm1_check"
    /\ owner[1] = 1
    /\ IF bal[1] > InitBal
       THEN /\ owner' = [owner EXCEPT ![1] = 0]
            /\ pc' = [pc EXCEPT ![1] = "done"]
            /\ UNCHANGED <<bal, version, snap1, snap2, waiters, waitMu, sleeping>>
       ELSE /\ snap1' = version[1]
            /\ owner' = [owner EXCEPT ![1] = 0]
            /\ pc' = [pc EXCEPT ![1] = "arm2_lock"]
            /\ UNCHANGED <<bal, version, snap2, waiters, waitMu, sleeping>>

WaiterArm2Lock ==
    /\ pc[1] = "arm2_lock"
    /\ owner[2] = 0
    /\ owner' = [owner EXCEPT ![2] = 1]
    /\ pc' = [pc EXCEPT ![1] = "arm2_check"]
    /\ UNCHANGED <<bal, version, snap1, snap2, waiters, waitMu, sleeping>>

WaiterArm2Check ==
    /\ pc[1] = "arm2_check"
    /\ owner[2] = 2 - 1
    /\ IF bal[2] > InitBal
       THEN /\ owner' = [owner EXCEPT ![2] = 0]
            /\ pc' = [pc EXCEPT ![1] = "done"]
            /\ UNCHANGED <<bal, version, snap1, snap2, waiters, waitMu, sleeping>>
       ELSE /\ snap2' = version[2]
            /\ owner' = [owner EXCEPT ![2] = 0]
            /\ pc' = [pc EXCEPT ![1] = "wait_lock"]
            /\ UNCHANGED <<bal, version, snap1, waiters, waitMu, sleeping>>

WaiterWaitLock ==
    /\ pc[1] = "wait_lock"
    /\ waitMu = 0
    /\ waitMu' = 1
    /\ waiters' = waiters + 1
    /\ pc' = [pc EXCEPT ![1] = "wait_check"]
    /\ UNCHANGED <<owner, bal, version, snap1, snap2, sleeping>>

WaiterWaitCheck ==
    /\ pc[1] = "wait_check"
    /\ waitMu = 1
    /\ IF version[1] # snap1 \/ version[2] # snap2
       THEN /\ waiters' = waiters - 1
            /\ waitMu' = 0
            /\ pc' = [pc EXCEPT ![1] = "arm1_lock"]
            /\ UNCHANGED <<owner, bal, version, snap1, snap2, sleeping>>
       ELSE /\ waitMu' = 0
            /\ sleeping' = [sleeping EXCEPT ![1] = TRUE]
            /\ pc' = [pc EXCEPT ![1] = "asleep"]
            /\ UNCHANGED <<owner, bal, version, snap1, snap2, waiters>>

WaiterWake ==
    /\ pc[1] = "asleep"
    /\ sleeping[1] = FALSE
    /\ waitMu = 0
    /\ waitMu' = 1
    /\ waiters' = waiters - 1
    /\ pc' = [pc EXCEPT ![1] = "wake_unlock"]
    /\ UNCHANGED <<owner, bal, version, snap1, snap2, sleeping>>

WaiterWakeUnlock ==
    /\ pc[1] = "wake_unlock"
    /\ waitMu = 1
    /\ waitMu' = 0
    /\ pc' = [pc EXCEPT ![1] = "arm1_lock"]
    /\ UNCHANGED <<owner, bal, version, snap1, snap2, waiters, sleeping>>

AllDone == \A t \in Threads : pc[t] = "done"

StutterDone ==
    /\ AllDone
    /\ UNCHANGED vars

Next ==
    \/ \E t \in Threads \ {1} :
           MutAcquireFirst(t)
        \/ MutAcquireSecondAndTransfer(t)
        \/ MutBumpAndRelease(t)
        \/ MutNotifyCheck(t)
        \/ MutBroadcastAndUnlock(t)
    \/ WaiterArm1Lock
    \/ WaiterArm1Check
    \/ WaiterArm2Lock
    \/ WaiterArm2Check
    \/ WaiterWaitLock
    \/ WaiterWaitCheck
    \/ WaiterWake
    \/ WaiterWakeUnlock
    \/ StutterDone

Spec == Init /\ [][Next]_vars /\ WF_vars(Next)

TypeOK ==
    /\ pc \in [Threads -> {"idle", "lock1", "lock2", "notify_check", "notify_broadcast",
                           "arm1_lock", "arm1_check", "arm2_lock", "arm2_check",
                           "wait_lock", "wait_check", "asleep", "wake_unlock", "done"}]
    /\ owner \in [Cowns -> ({0} \cup Threads)]
    /\ bal \in [Cowns -> Nat]
    /\ version \in [Cowns -> Nat]
    /\ snap1 \in Nat
    /\ snap2 \in Nat
    /\ waiters \in Nat
    /\ waitMu \in ({0} \cup Threads)
    /\ sleeping \in [Threads -> BOOLEAN]

CanonicalOrder ==
    \A t \in Threads \ {1} :
        pc[t] = "lock2" => (First(t) < Second(t) /\ owner[First(t)] = t /\ owner[Second(t)] = t)

LockHierarchyDisjoint ==
    \A t \in Threads :
        waitMu = t => \A c \in Cowns : owner[c] # t

BalanceConservation ==
    bal[1] + bal[2] + bal[3] = 3 * InitBal

EventuallyAllDone == <>AllDone

====
