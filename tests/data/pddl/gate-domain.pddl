; Passages bloqués — domaine de test de gagent_splanner.
; (blocked ?a ?b) est statique et n'apparaît qu'en précondition négative.
(define (domain gate)
  (:requirements :strips :negative-preconditions)
  (:predicates (at ?x) (road ?a ?b) (blocked ?a ?b))

  (:action move
    :parameters (?from ?to)
    :precondition (and (at ?from) (road ?from ?to) (not (blocked ?from ?to)))
    :effect (and (at ?to) (not (at ?from)))))
