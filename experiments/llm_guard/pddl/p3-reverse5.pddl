(define (problem inverse5) (:domain blocks) (:objects a b c d e)
  (:init (on a b) (on b c) (on c d) (on d e) (ontable e) (clear a) (handempty))
  (:goal (and (on e d) (on d c) (on c b) (on b a))))
