---- MODULE BoCScheduler ----
EXTENDS Naturals, Sequences, FiniteSets

CONSTANTS NumCowns, Transfers

ParallelCyclicTransfers == << <<1, 2, 3>>, <<2, 3, 2>>, <<3, 4, 1>>, <<4, 1, 2>> >>

Cowns == 1..NumCowns
Bids == 1..Len(Transfers)

VARIABLES
    balances,
    queues,
    state,
    spawnOrder,
    heldBy

vars == <<balances, queues, state, spawnOrder, heldBy>>

ReqSet(b) == {Transfers[b][1], Transfers[b][2]}

Init ==
    /\ balances = [c \in Cowns |-> 10]
    /\ queues = [c \in Cowns |-> <<>>]
    /\ state = [b \in Bids |-> "unspawned"]
    /\ spawnOrder = <<>>
    /\ heldBy = [c \in Cowns |-> 0]

Spawn(b) ==
    /\ state[b] = "unspawned"
    /\ LET req == ReqSet(b)
       IN /\ queues' = [c \in Cowns |-> IF c \in req THEN Append(queues[c], b) ELSE queues[c]]
          /\ state' = [state EXCEPT ![b] = "queued"]
          /\ spawnOrder' = Append(spawnOrder, b)
          /\ UNCHANGED <<balances, heldBy>>

CanAcquire(b) ==
    /\ state[b] = "queued"
    /\ \A c \in ReqSet(b) : Len(queues[c]) > 0 /\ Head(queues[c]) = b /\ heldBy[c] = 0

Acquire(b) ==
    /\ CanAcquire(b)
    /\ state' = [state EXCEPT ![b] = "running"]
    /\ heldBy' = [c \in Cowns |-> IF c \in ReqSet(b) THEN b ELSE heldBy[c]]
    /\ UNCHANGED <<balances, queues, spawnOrder>>

Finish(b) ==
    /\ state[b] = "running"
    /\ LET src == Transfers[b][1]
           dst == Transfers[b][2]
           amt == Transfers[b][3]
           req == ReqSet(b)
           newBal == IF balances[src] >= amt
                     THEN [balances EXCEPT ![src] = balances[src] - amt, ![dst] = balances[dst] + amt]
                     ELSE balances
       IN /\ balances' = newBal
          /\ queues' = [c \in Cowns |-> IF c \in req THEN Tail(queues[c]) ELSE queues[c]]
          /\ heldBy' = [c \in Cowns |-> IF c \in req THEN 0 ELSE heldBy[c]]
          /\ state' = [state EXCEPT ![b] = "done"]
          /\ UNCHANGED spawnOrder

AllDone == \A b \in Bids : state[b] = "done"

Stutter == AllDone /\ UNCHANGED vars

Next ==
    \/ \E b \in Bids : Spawn(b)
    \/ \E b \in Bids : Acquire(b)
    \/ \E b \in Bids : Finish(b)
    \/ Stutter

Spec ==
    /\ Init
    /\ [][Next]_vars
    /\ \A b \in Bids : WF_vars(Spawn(b)) /\ WF_vars(Acquire(b)) /\ WF_vars(Finish(b))

SumBalances[S \in SUBSET Cowns] ==
    IF S = {} THEN 0
    ELSE LET c == CHOOSE x \in S : TRUE
         IN balances[c] + SumBalances[S \ {c}]

SpawnIdx(b) ==
    CHOOSE i \in 1..Len(spawnOrder) : spawnOrder[i] = b

SpawnedSet == {spawnOrder[i] : i \in 1..Len(spawnOrder)}

TypeOK ==
    /\ \A c \in Cowns : balances[c] >= 0
    /\ \A b \in Bids : state[b] \in {"unspawned", "queued", "running", "done"}
    /\ \A c \in Cowns : heldBy[c] \in (0..Len(Transfers))

MutualExclusion ==
    \A b1, b2 \in Bids :
        (b1 /= b2 /\ state[b1] = "running" /\ state[b2] = "running") =>
            (ReqSet(b1) \cap ReqSet(b2) = {})

OwnershipMatchesState ==
    \A b \in Bids :
        (state[b] = "running") => (\A c \in ReqSet(b) : heldBy[c] = b)

CausalOrderPreserved ==
    \A b1, b2 \in SpawnedSet :
        (SpawnIdx(b1) < SpawnIdx(b2) /\ ReqSet(b1) \cap ReqSet(b2) /= {} /\ state[b2] \in {"running", "done"}) =>
            state[b1] = "done"

MoneyConserved ==
    SumBalances[Cowns] = NumCowns * 10

EventuallyAllDone == <>AllDone

NoParallelExecution ==
    Cardinality({b \in Bids : state[b] = "running"}) <= 1

====
