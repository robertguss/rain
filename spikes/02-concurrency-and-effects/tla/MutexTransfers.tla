---- MODULE MutexTransfers ----
EXTENDS Naturals, Sequences

CONSTANTS NumAccounts, Transfers, UseCanonicalOrder

CyclicThree == << <<1, 2, 3>>, <<2, 3, 2>>, <<3, 1, 1>> >>

Accounts == 1..NumAccounts
Tids == 1..Len(Transfers)

VARIABLES
    owner,
    balances,
    pc

vars == <<owner, balances, pc>>

FirstLock(t) ==
    LET a == Transfers[t][1]
        b == Transfers[t][2]
    IN IF UseCanonicalOrder /\ b < a THEN b ELSE a

SecondLock(t) ==
    LET a == Transfers[t][1]
        b == Transfers[t][2]
    IN IF UseCanonicalOrder /\ b < a THEN a ELSE b

Init ==
    /\ owner = [a \in Accounts |-> 0]
    /\ balances = [a \in Accounts |-> 10]
    /\ pc = [t \in Tids |-> "start"]

LockFirst(t) ==
    /\ pc[t] = "start"
    /\ owner[FirstLock(t)] = 0
    /\ owner' = [owner EXCEPT ![FirstLock(t)] = t]
    /\ pc' = [pc EXCEPT ![t] = "hold1"]
    /\ UNCHANGED balances

LockSecond(t) ==
    /\ pc[t] = "hold1"
    /\ owner[SecondLock(t)] = 0
    /\ owner' = [owner EXCEPT ![SecondLock(t)] = t]
    /\ pc' = [pc EXCEPT ![t] = "hold2"]
    /\ UNCHANGED balances

TransferAndUnlock(t) ==
    /\ pc[t] = "hold2"
    /\ LET src == Transfers[t][1]
           dst == Transfers[t][2]
           amt == Transfers[t][3]
           newBal == IF balances[src] >= amt
                     THEN [balances EXCEPT ![src] = balances[src] - amt, ![dst] = balances[dst] + amt]
                     ELSE balances
       IN /\ balances' = newBal
          /\ owner' = [a \in Accounts |-> IF owner[a] = t THEN 0 ELSE owner[a]]
          /\ pc' = [pc EXCEPT ![t] = "done"]

AllDone == \A t \in Tids : pc[t] = "done"

Stutter == AllDone /\ UNCHANGED vars

Next ==
    \/ \E t \in Tids : LockFirst(t)
    \/ \E t \in Tids : LockSecond(t)
    \/ \E t \in Tids : TransferAndUnlock(t)
    \/ Stutter

Spec == Init /\ [][Next]_vars

====
