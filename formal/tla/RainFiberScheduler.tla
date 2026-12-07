---- MODULE RainFiberScheduler ----
EXTENDS Naturals, FiniteSets, Sequences

CONSTANTS Workers, Waiters, Writer

VARIABLES queue, state, home, snapshot, version, doorbell, parent, pending

vars == <<queue, state, home, snapshot, version, doorbell, parent, pending>>

Fibers == Waiters \cup {Writer}
States == {"new", "queued", "running", "arming", "parked", "ready",
           "notifying", "notified", "completed"}
OnWorker == {"running", "arming", "notifying", "notified"}

Active == {f \in Fibers : state[f] \notin {"new", "completed"}}
Running(w) == {f \in Fibers : home[f] = w /\ state[f] \in OnWorker}
QueueMembers == {queue[i] : i \in 1..Len(queue)}

Init ==
    /\ queue = <<>>
    /\ state = [f \in Fibers |-> "new"]
    /\ home = [f \in Fibers |-> 0]
    /\ snapshot = [f \in Waiters |-> 0]
    /\ version = 0
    /\ doorbell = [w \in Workers |-> FALSE]
    /\ parent = "spawning"
    /\ pending = 0

Spawn(f) ==
    /\ parent = "spawning"
    /\ state[f] = "new"
    /\ queue' = Append(queue, f)
    /\ state' = [state EXCEPT ![f] = "queued"]
    /\ pending' = pending + 1
    /\ UNCHANGED <<home, snapshot, version, doorbell, parent>>

Dispatch(w) ==
    /\ Running(w) = {}
    /\ queue # <<>>
    /\ LET f == Head(queue) IN
        /\ state' = [state EXCEPT ![f] = "running"]
        /\ home' = [home EXCEPT ![f] = w]
    /\ queue' = Tail(queue)
    /\ UNCHANGED <<snapshot, version, doorbell, parent, pending>>

ArmRetry(f) ==
    /\ state[f] = "running"
    /\ version = 0
    /\ snapshot' = [snapshot EXCEPT ![f] = version]
    /\ state' = [state EXCEPT ![f] = "arming"]
    /\ UNCHANGED <<queue, home, version, doorbell, parent, pending>>

Park(f) ==
    /\ state[f] = "arming"
    /\ state' = [state EXCEPT ![f] = IF version = snapshot[f] THEN "parked" ELSE "running"]
    /\ UNCHANGED <<queue, home, snapshot, version, doorbell, parent, pending>>

Publish ==
    /\ state[Writer] = "running"
    /\ version = 0
    /\ version' = 1
    /\ state' = [state EXCEPT ![Writer] = "notifying"]
    /\ UNCHANGED <<queue, home, snapshot, doorbell, parent, pending>>

Notify ==
    /\ state[Writer] = "notifying"
    /\ doorbell' = [w \in Workers |-> TRUE]
    /\ state' = [state EXCEPT ![Writer] = "notified"]
    /\ UNCHANGED <<queue, home, snapshot, version, parent, pending>>

Wake(w) ==
    /\ doorbell[w]
    /\ Running(w) = {}
    /\ doorbell' = [doorbell EXCEPT ![w] = FALSE]
    /\ state' = [f \in Fibers |->
        IF f \in Waiters /\ home[f] = w /\ state[f] = "parked"
        THEN IF version # snapshot[f] THEN "ready" ELSE state[f]
        ELSE state[f]]
    /\ UNCHANGED <<queue, home, snapshot, version, parent, pending>>

Resume(w, f) ==
    /\ state[f] = "ready"
    /\ home[f] = w
    /\ Running(w) = {}
    /\ state' = [state EXCEPT ![f] = "running"]
    /\ UNCHANGED <<queue, home, snapshot, version, doorbell, parent, pending>>

Finish(f) ==
    /\ IF f = Writer THEN state[f] = "notified" ELSE state[f] = "running" /\ version = 1
    /\ state' = [state EXCEPT ![f] = "completed"]
    /\ pending' = pending - 1
    /\ parent' = IF parent = "waiting" /\ pending = 1 THEN "checking" ELSE parent
    /\ UNCHANGED <<queue, home, snapshot, version, doorbell>>

BeginJoin ==
    /\ parent = "spawning"
    /\ \A f \in Fibers : state[f] # "new"
    /\ parent' = "checking"
    /\ UNCHANGED <<queue, state, home, snapshot, version, doorbell, pending>>

CheckJoin ==
    /\ parent = "checking"
    /\ parent' = IF pending = 0 THEN "joined" ELSE "waiting"
    /\ UNCHANGED <<queue, state, home, snapshot, version, doorbell, pending>>

Exit ==
    /\ parent = "joined"
    /\ parent' = "exited"
    /\ UNCHANGED <<queue, state, home, snapshot, version, doorbell, pending>>

Done == parent = "exited"

Next ==
    \/ \E f \in Fibers : Spawn(f) \/ Finish(f)
    \/ \E w \in Workers : Dispatch(w) \/ Wake(w) \/ \E f \in Fibers : Resume(w, f)
    \/ \E f \in Waiters : ArmRetry(f) \/ Park(f)
    \/ Publish
    \/ Notify
    \/ BeginJoin
    \/ CheckJoin
    \/ Exit
    \/ Done /\ UNCHANGED vars

Spec == Init /\ [][Next]_vars /\ WF_vars(Next)

TypeOK ==
    /\ state \in [Fibers -> States]
    /\ home \in [Fibers -> Workers \cup {0}]
    /\ snapshot \in [Waiters -> 0..1]
    /\ version \in 0..1
    /\ doorbell \in [Workers -> BOOLEAN]
    /\ parent \in {"spawning", "checking", "waiting", "joined", "exited"}
    /\ pending \in 0..Cardinality(Fibers)
    /\ QueueMembers \subseteq Fibers

QueueAndWorkers ==
    /\ QueueMembers = {f \in Fibers : state[f] = "queued"}
    /\ Cardinality(QueueMembers) = Len(queue)
    /\ \A w \in Workers : Cardinality(Running(w)) <= 1
    /\ \A f \in Fibers : (home[f] = 0) = (state[f] \in {"new", "queued"})

NoLostWake ==
    /\ \A f \in Waiters :
        (state[f] = "parked" /\ version # snapshot[f]) =>
            doorbell[home[f]] \/ state[Writer] = "notifying"
    /\ parent = "waiting" => pending > 0

NoOrphans ==
    /\ pending = Cardinality(Active)
    /\ parent \in {"joined", "exited"} => \A f \in Fibers : state[f] = "completed"

EventuallyExit == <>Done

====
