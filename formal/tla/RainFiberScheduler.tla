---- MODULE RainFiberScheduler ----
EXTENDS Naturals, FiniteSets, Sequences

CONSTANTS Workers, Waiters, Writer, MaxVersion

VARIABLES queue, state, home, snapshot, version, doorbell, wstate, parent, pending

vars == <<queue, state, home, snapshot, version, doorbell, wstate, parent, pending>>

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
    /\ wstate = [w \in Workers |-> "idle"]
    /\ parent = "spawning"
    /\ pending = 0

Spawn(f) ==
    /\ parent = "spawning"
    /\ state[f] = "new"
    /\ queue' = Append(queue, f)
    /\ state' = [state EXCEPT ![f] = "queued"]
    /\ pending' = pending + 1
    /\ UNCHANGED <<home, snapshot, version, doorbell, wstate, parent>>

Dispatch(w) ==
    /\ Running(w) = {}
    /\ wstate[w] = "idle"
    /\ queue # <<>>
    /\ LET f == Head(queue) IN
        /\ state' = [state EXCEPT ![f] = "running"]
        /\ home' = [home EXCEPT ![f] = w]
    /\ queue' = Tail(queue)
    /\ UNCHANGED <<snapshot, version, doorbell, wstate, parent, pending>>

ArmRetry(f) ==
    /\ state[f] = "running"
    /\ version < MaxVersion
    /\ snapshot' = [snapshot EXCEPT ![f] = version]
    /\ state' = [state EXCEPT ![f] = "arming"]
    /\ UNCHANGED <<queue, home, version, doorbell, wstate, parent, pending>>

Park(f) ==
    /\ state[f] = "arming"
    /\ state' = [state EXCEPT ![f] = IF version = snapshot[f] THEN "parked" ELSE "running"]
    /\ UNCHANGED <<queue, home, snapshot, version, doorbell, wstate, parent, pending>>

Publish ==
    /\ state[Writer] = "running"
    /\ version < MaxVersion
    /\ version' = version + 1
    /\ state' = [state EXCEPT ![Writer] = "notifying"]
    /\ UNCHANGED <<queue, home, snapshot, doorbell, wstate, parent, pending>>

Notify ==
    /\ state[Writer] = "notifying"
    /\ doorbell' = [w \in Workers |-> TRUE]
    /\ state' = [state EXCEPT ![Writer] = IF version < MaxVersion THEN "running" ELSE "notified"]
    /\ UNCHANGED <<queue, home, snapshot, version, wstate, parent, pending>>

DrainDoorbell(w) ==
    /\ doorbell[w]
    /\ wstate[w] = "idle"
    /\ Running(w) = {}
    /\ doorbell' = [doorbell EXCEPT ![w] = FALSE]
    /\ wstate' = [wstate EXCEPT ![w] = "rechecking"]
    /\ UNCHANGED <<queue, state, home, snapshot, version, parent, pending>>

RecheckWaiters(w) ==
    /\ wstate[w] = "rechecking"
    /\ Running(w) = {}
    /\ wstate' = [wstate EXCEPT ![w] = "idle"]
    /\ state' = [f \in Fibers |->
        IF f \in Waiters /\ home[f] = w /\ state[f] = "parked"
        THEN IF version # snapshot[f] THEN "ready" ELSE state[f]
        ELSE state[f]]
    /\ UNCHANGED <<queue, home, snapshot, version, doorbell, parent, pending>>

Resume(w, f) ==
    /\ state[f] = "ready"
    /\ home[f] = w
    /\ wstate[w] = "idle"
    /\ Running(w) = {}
    /\ state' = [state EXCEPT ![f] = "running"]
    /\ UNCHANGED <<queue, home, snapshot, version, doorbell, wstate, parent, pending>>

Finish(f) ==
    /\ IF f = Writer THEN state[f] = "notified" ELSE state[f] = "running" /\ version = MaxVersion
    /\ state' = [state EXCEPT ![f] = "completed"]
    /\ pending' = pending - 1
    /\ parent' = IF parent = "waiting" /\ pending = 1 THEN "checking" ELSE parent
    /\ UNCHANGED <<queue, home, snapshot, version, doorbell, wstate>>

BeginJoin ==
    /\ parent = "spawning"
    /\ (state[Writer] # "new" \/ \A f \in Waiters : state[f] = "new")
    /\ parent' = "checking"
    /\ UNCHANGED <<queue, state, home, snapshot, version, doorbell, wstate, pending>>

CheckJoin ==
    /\ parent = "checking"
    /\ parent' = IF pending = 0 THEN "joined" ELSE "waiting"
    /\ UNCHANGED <<queue, state, home, snapshot, version, doorbell, wstate, pending>>

Exit ==
    /\ parent = "joined"
    /\ parent' = "exited"
    /\ UNCHANGED <<queue, state, home, snapshot, version, doorbell, wstate, pending>>

Done == parent = "exited"

Next ==
    \/ \E f \in Fibers : Spawn(f) \/ Finish(f)
    \/ \E w \in Workers :
        Dispatch(w) \/ DrainDoorbell(w) \/ RecheckWaiters(w) \/ \E f \in Fibers : Resume(w, f)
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
    /\ snapshot \in [Waiters -> 0..MaxVersion]
    /\ version \in 0..MaxVersion
    /\ doorbell \in [Workers -> BOOLEAN]
    /\ wstate \in [Workers -> {"idle", "rechecking"}]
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
            doorbell[home[f]] \/ wstate[home[f]] = "rechecking" \/ state[Writer] = "notifying"
    /\ parent = "waiting" => pending > 0

NoOrphans ==
    /\ pending = Cardinality(Active)
    /\ parent \in {"joined", "exited"} => \A f \in Fibers : state[f] \in {"new", "completed"}

EventuallyExit == <>Done

====
