; La route a -> b existe mais elle est bloquée ; but : arriver en b.
(define (problem passage)
  (:domain gate)
  (:objects a b)
  (:init (at a) (road a b) (blocked a b))
  (:goal (at b)))
