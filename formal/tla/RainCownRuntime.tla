---- MODULE RainCownRuntime ----
EXTENDS Naturals

CONSTANTS Threads, Cowns, InitBal, TransferAmt

VARIABLES pc, owner, bal

vars == <<pc, owner, bal>>

First(t) ==
    IF t = 1 THEN 1
    ELSE IF t = 2 THEN 2
    ELSE 1

Second(t) ==
    IF t = 1 THEN 2
    ELSE IF t = 2 THEN 3
    ELSE 3

Src(t) ==
    IF t = 1 THEN 1
    ELSE IF t = 2 THEN 2
    ELSE 3

Dst(t) ==
    IF t = 1 THEN 2
    ELSE IF t = 2 THEN 3
    ELSE 1

Init ==
    /\ pc = [t \in Threads |-> "idle"]
    /\ owner = [c \in Cowns |-> 0]
    /\ bal = [c \in Cowns |-> InitBal]

AcquireFirst(t) ==
    /\ pc[t] = "idle"
    /\ owner[First(t)] = 0
    /\ owner' = [owner EXCEPT ![First(t)] = t]
    /\ pc' = [pc EXCEPT ![t] = "lock1"]
    /\ UNCHANGED bal

AcquireSecondAndTransfer(t) ==
    /\ pc[t] = "lock1"
    /\ owner[Second(t)] = 0
    /\ owner' = [owner EXCEPT ![Second(t)] = t]
    /\ pc' = [pc EXCEPT ![t] = "lock2"]
    /\ bal' = IF bal[Src(t)] >= TransferAmt
              THEN [bal EXCEPT ![Src(t)] = @ - TransferAmt, ![Dst(t)] = @ + TransferAmt]
              ELSE bal

ReleaseAll(t) ==
    /\ pc[t] = "lock2"
    /\ owner' = [owner EXCEPT ![Second(t)] = 0, ![First(t)] = 0]
    /\ pc' = [pc EXCEPT ![t] = "done"]
    /\ UNCHANGED bal

AllDone == \A t \in Threads : pc[t] = "done"

StutterDone ==
    /\ AllDone
    /\ UNCHANGED vars

Next ==
    \/ \E t \in Threads : AcquireFirst(t) \/ AcquireSecondAndTransfer(t) \/ ReleaseAll(t)
    \/ StutterDone

Spec == Init /\ [][Next]_vars /\ WF_vars(Next)

TypeOK ==
    /\ pc \in [Threads -> {"idle", "lock1", "lock2", "done"}]
    /\ owner \in [Cowns -> ({0} \cup Threads)]
    /\ bal \in [Cowns -> Nat]

CanonicalOrder ==
    \A t \in Threads :
        pc[t] = "lock2" => (First(t) < Second(t) /\ owner[First(t)] = t /\ owner[Second(t)] = t)

BalanceConservation ==
    bal[1] + bal[2] + bal[3] = 3 * InitBal

EventuallyAllDone == <>AllDone

====
